#include "../include/DiffService.h"

#include <algorithm>
#include <cstddef>
#include <set>
#include <vector>

#include "../include/Blob.h"
#include "../include/Repository.h"
#include "../include/WorkingTree.h"

namespace {

/// 一条待输出的行：类型、原始字节（含末尾 '\n'，若原内容有）、以及两侧行号。
struct EditEntry {
    enum Kind { CONTEXT, DELETE, ADD };

    Kind kind;
    std::string text;  // 原始行内容；末尾可能有 '\n'，也可能没有
    int oldLine;       // 1 基旧行号；ADD 为 0
    int newLine;       // 1 基新行号；DELETE 为 0
};

/**
 * 按 '\n' 切分内容：每个元素保留行尾的 '\n'（最后一行可能没有）。
 * 空内容得到空列表，因此“空文件”与“0 行文件”是同一件事。
 * 保留 '\n' 让 LCS 直接按原始字节比较：CRLF 的 "...\r\n" 与 LF 的 "...\n"
 * 自然不相等，而 '\r' 也会原样出现在输出里。
 */
std::vector<std::string> splitLines(const std::string& contents) {
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (start < contents.size()) {
        const std::size_t newline = contents.find('\n', start);
        if (newline == std::string::npos) {
            lines.push_back(contents.substr(start));
            break;
        }
        lines.push_back(contents.substr(start, newline - start + 1));
        start = newline + 1;
    }
    return lines;
}

/**
 * 用 LCS 生成编辑序列。
 *
 * dp[i][j] = LCS(oldLines[i..], newLines[j..]) 的长度，从后往前填表。
 * 回溯时：
 *   - 两侧当前行相同 → 上下文行；
 *   - 否则若 dp[i+1][j] >= dp[i][j+1]（删除旧行不会让 LCS 变短）→ 删除旧行；
 *   - 否则添加新行。
 * “相等时优先删除旧行”就是 README 要求的唯一性规则。
 */
std::vector<EditEntry> buildEdits(const std::vector<std::string>& oldLines,
                                  const std::vector<std::string>& newLines) {
    const std::size_t oldCount = oldLines.size();
    const std::size_t newCount = newLines.size();

    std::vector<std::vector<int> > dp(oldCount + 1,
                                      std::vector<int>(newCount + 1, 0));
    for (std::size_t i = oldCount; i-- > 0;) {
        for (std::size_t j = newCount; j-- > 0;) {
            if (oldLines[i] == newLines[j]) {
                dp[i][j] = dp[i + 1][j + 1] + 1;
            } else {
                dp[i][j] = std::max(dp[i + 1][j], dp[i][j + 1]);
            }
        }
    }

    std::vector<EditEntry> edits;
    std::size_t i = 0;
    std::size_t j = 0;
    while (i < oldCount || j < newCount) {
        if (i < oldCount && j < newCount && oldLines[i] == newLines[j]) {
            edits.push_back(EditEntry{EditEntry::CONTEXT, oldLines[i],
                                      static_cast<int>(i) + 1,
                                      static_cast<int>(j) + 1});
            ++i;
            ++j;
        } else if (i < oldCount
                   && (j == newCount || dp[i + 1][j] >= dp[i][j + 1])) {
            edits.push_back(EditEntry{EditEntry::DELETE, oldLines[i],
                                      static_cast<int>(i) + 1, 0});
            ++i;
        } else {
            edits.push_back(EditEntry{EditEntry::ADD, newLines[j], 0,
                                      static_cast<int>(j) + 1});
            ++j;
        }
    }
    return edits;
}

/// 输出一条编辑行；无结尾换行的行再补一行 `\ No newline at end of file`。
void appendEditLine(std::string& out, const EditEntry& edit) {
    char prefix = ' ';
    if (edit.kind == EditEntry::DELETE) {
        prefix = '-';
    } else if (edit.kind == EditEntry::ADD) {
        prefix = '+';
    }

    out += prefix;
    out += edit.text;
    if (edit.text.empty() || edit.text.back() != '\n') {
        // 先把这一行的内容终止掉，再输出“没有末尾换行”的标记。
        out += '\n';
        out += "\\ No newline at end of file\n";
    }
}

/**
 * 把编辑序列切成 hunk 并渲染。
 *
 * 1. 相邻的 DELETE/ADD（无上下文分隔）属于同一个变更块；
 * 2. 两个变更块之间不超过 6 个上下文行时合并为一个 hunk；
 * 3. 每个 hunk 前后各带 3 行上下文（到文件边界为止）。
 */
std::string renderHunks(const std::vector<EditEntry>& edits) {
    struct Range {
        std::size_t first;  // 第一个变更行的下标
        std::size_t last;   // 最后一个变更行的下标
    };

    std::vector<Range> changes;
    std::size_t index = 0;
    while (index < edits.size()) {
        if (edits[index].kind == EditEntry::CONTEXT) {
            ++index;
            continue;
        }
        const std::size_t first = index;
        while (index < edits.size()
               && edits[index].kind != EditEntry::CONTEXT) {
            ++index;
        }
        changes.push_back(Range{first, index - 1});
    }
    if (changes.empty()) {
        return std::string();
    }

    // 7 个及以上未修改行会分开 hunk；恰好 6 个仍然合并。
    std::vector<Range> hunks;
    hunks.push_back(changes[0]);
    for (std::size_t c = 1; c < changes.size(); ++c) {
        const std::size_t gap = changes[c].first - hunks.back().last - 1;
        if (gap <= 6) {
            hunks.back().last = changes[c].last;
        } else {
            hunks.push_back(changes[c]);
        }
    }

    std::string out;
    for (const Range& hunk : hunks) {
        const std::size_t start = (hunk.first >= 3) ? hunk.first - 3 : 0;
        const std::size_t end = std::min(edits.size(), hunk.last + 1 + 3);

        // 行数确实为 0 的一侧起始行写 0；否则取该侧第一行的真实行号。
        int oldStart = 0;
        int newStart = 0;
        int oldCount = 0;
        int newCount = 0;
        for (std::size_t e = start; e < end; ++e) {
            if (edits[e].kind != EditEntry::ADD) {
                if (oldCount == 0) {
                    oldStart = edits[e].oldLine;
                }
                ++oldCount;
            }
            if (edits[e].kind != EditEntry::DELETE) {
                if (newCount == 0) {
                    newStart = edits[e].newLine;
                }
                ++newCount;
            }
        }

        out += "@@ -" + std::to_string(oldStart) + "," + std::to_string(oldCount)
               + " +" + std::to_string(newStart) + ","
               + std::to_string(newCount) + " @@\n";

        for (std::size_t e = start; e < end; ++e) {
            appendEditLine(out, edits[e]);
        }
    }
    return out;
}

} // namespace

std::string DiffService::diffFile(const std::string& filename, bool oldExists,
                                  const std::string& oldContents, bool newExists,
                                  const std::string& newContents) {
    if (oldExists && newExists && oldContents == newContents) {
        return std::string();  // 内容相同：这个文件不参与输出
    }

    std::string out;
    out += "diff --gitlite a/" + filename + " b/" + filename + "\n";
    out += std::string("--- ") + (oldExists ? "a/" + filename : "/dev/null")
           + "\n";
    out += std::string("+++ ") + (newExists ? "b/" + filename : "/dev/null")
           + "\n";

    // 不存在的一侧视为 0 行（空内容），因此新增/删除空文件只有文件头。
    const std::vector<std::string> oldLines =
        splitLines(oldExists ? oldContents : std::string());
    const std::vector<std::string> newLines =
        splitLines(newExists ? newContents : std::string());

    out += renderHunks(buildEdits(oldLines, newLines));
    return out;
}

std::string DiffService::diffSnapshots(const Repository& repository,
                                       const Commit::FileSnapshot& oldFiles,
                                       const Commit::FileSnapshot& newFiles) {
    std::set<std::string> filenames;
    for (const auto& entry : oldFiles) {
        filenames.insert(entry.first);
    }
    for (const auto& entry : newFiles) {
        filenames.insert(entry.first);
    }

    std::string out;
    for (const std::string& filename : filenames) {
        const Commit::FileSnapshot::const_iterator oldIt =
            oldFiles.find(filename);
        const Commit::FileSnapshot::const_iterator newIt =
            newFiles.find(filename);
        const bool oldExists = oldIt != oldFiles.end();
        const bool newExists = newIt != newFiles.end();

        if (oldExists && newExists && oldIt->second == newIt->second) {
            continue;  // 同一个 Blob：内容必然相同
        }

        const std::string oldContents =
            oldExists ? repository.readBlob(oldIt->second).getContents()
                      : std::string();
        const std::string newContents =
            newExists ? repository.readBlob(newIt->second).getContents()
                      : std::string();
        out += diffFile(filename, oldExists, oldContents, newExists,
                        newContents);
    }
    return out;
}

std::string DiffService::diffAgainstWorkingTree(
    const Repository& repository, const Commit::FileSnapshot& oldFiles,
    const WorkingTree& tree) {
    std::string out;
    // 只遍历旧提交跟踪的文件：工作目录中新增的未跟踪文件不参与比较。
    for (const auto& entry : oldFiles) {
        const std::string& filename = entry.first;
        const std::string oldContents =
            repository.readBlob(entry.second).getContents();

        if (!tree.isFile(filename)) {
            // 提交跟踪但工作目录已删除 → 输出为删除。
            out += diffFile(filename, true, oldContents, false, std::string());
        } else {
            const std::string newContents = tree.readFile(filename);
            out += diffFile(filename, true, oldContents, true, newContents);
        }
    }
    return out;
}
