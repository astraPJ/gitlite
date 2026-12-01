#include "../include/MergeService.h"

#include <queue>
#include <set>

#include "../include/Blob.h"
#include "../include/GitliteException.h"
#include "../include/Repository.h"
#include "../include/StagingArea.h"
#include "../include/WorkingTree.h"

namespace {

/// 快照中是否存在该路径。
bool hasEntry(const Commit::FileSnapshot& files, const std::string& path) {
    return files.count(path) != 0;
}

/**
 * 两个快照在 path 上的“状态”是否相同：
 * 都不存在，或都存在且 Blob id 相同。
 * 用它同时表达“未修改”和“以相同方式修改”。
 */
bool sameEntry(const Commit::FileSnapshot& left,
               const Commit::FileSnapshot& right,
               const std::string& path) {
    const Commit::FileSnapshot::const_iterator leftIt = left.find(path);
    const Commit::FileSnapshot::const_iterator rightIt = right.find(path);
    if ((leftIt == left.end()) != (rightIt == right.end())) {
        return false;
    }
    return leftIt == left.end() || leftIt->second == rightIt->second;
}

/// 确保冲突标记中的一段内容以 '\n' 结束；空内容（文件被删除）保持为空。
std::string withTrailingNewline(const std::string& contents) {
    if (contents.empty() || contents.back() == '\n') {
        return contents;
    }
    return contents + "\n";
}

/**
 * 生成 README 规定的冲突文件内容：
 *
 *     <<<<<<< HEAD\n
 *     contents of file in current branch\n
 *     =======\n
 *     contents of file in given branch\n
 *     >>>>>>>\n
 *
 * 三条标记行各占一行；已删除的一侧视为空内容，因此不会多出空行；
 * 某一侧内容不以换行结尾时先补一个换行；整个文件以最后一行的换行结束。
 */
std::string buildConflictContents(const std::string& currentContents,
                                  const std::string& givenContents) {
    std::string merged;
    merged += "<<<<<<< HEAD\n";
    merged += withTrailingNewline(currentContents);
    merged += "=======\n";
    merged += withTrailingNewline(givenContents);
    merged += ">>>>>>>\n";
    return merged;
}

} // namespace

MergeService::MergeService(Repository& repository, const WorkingTree& tree)
    : repository_(repository), tree_(tree) {}

std::string MergeService::findSplitPoint(const Commit& current,
                                         const Commit& given) const {
    // 1. 当前分支头的全部祖先（含自身），沿每个提交的所有父引用遍历：
    //    合并提交的两个父都要走，否则跨合并的祖先会漏掉。
    std::set<std::string> currentAncestors;
    std::vector<std::string> pending(1, current.getId());
    while (!pending.empty()) {
        const std::string commitId = pending.back();
        pending.pop_back();
        if (!currentAncestors.insert(commitId).second) {
            continue;
        }
        const Commit commit = repository_.readCommit(commitId);
        for (const std::string& parent : commit.getParents()) {
            pending.push_back(parent);
        }
    }

    // 2. 从给定分支头 BFS。父提交按 Commit 中保存的顺序入队，
    //    因而 criss-cross 等有多个公共祖先的图上结果也是确定的。
    std::queue<std::string> queue;
    std::set<std::string> visited;
    queue.push(given.getId());
    visited.insert(given.getId());
    while (!queue.empty()) {
        const std::string commitId = queue.front();
        queue.pop();
        if (currentAncestors.count(commitId) != 0) {
            return commitId;
        }
        const Commit commit = repository_.readCommit(commitId);
        for (const std::string& parent : commit.getParents()) {
            if (visited.insert(parent).second) {
                queue.push(parent);
            }
        }
    }

    // 初始提交是所有提交的公共祖先，正常情况下不可能走到这里。
    throw GitliteException("no common ancestor between branches");
}

MergeService::Plan MergeService::planMerge(const Commit& base,
                                           const Commit& current,
                                           const Commit& given) const {
    Plan plan;
    // 默认继承当前分支的完整快照：只有规则 1/5/6/8 会改它。
    plan.result = current.getFiles();

    const Commit::FileSnapshot& baseFiles = base.getFiles();
    const Commit::FileSnapshot& currentFiles = current.getFiles();
    const Commit::FileSnapshot& givenFiles = given.getFiles();

    // 三个快照的路径并集：base 中有而两边都删掉的路径也必须考虑（规则 3/6/7）。
    std::set<std::string> paths;
    for (const auto& entry : baseFiles) {
        paths.insert(entry.first);
    }
    for (const auto& entry : currentFiles) {
        paths.insert(entry.first);
    }
    for (const auto& entry : givenFiles) {
        paths.insert(entry.first);
    }

    for (const std::string& path : paths) {
        const bool currentChanged = !sameEntry(baseFiles, currentFiles, path);
        const bool givenChanged = !sameEntry(baseFiles, givenFiles, path);

        // 规则 2/4/7：给定分支没动过这个路径 → 保留当前分支的状态；
        // 工作目录也不动（包括当前删除、工作区重建为未跟踪文件的情况）。
        if (!givenChanged) {
            continue;
        }

        if (!currentChanged) {
            // 规则 1/5/6：只有给定分支修改 → 采用给定版本。
            if (hasEntry(givenFiles, path)) {
                plan.result[path] = givenFiles.at(path);
                plan.writes.push_back(path);
            } else {
                plan.result.erase(path);
                plan.deletes.push_back(path);
            }
            continue;
        }

        // 规则 3：两边以相同方式修改（包括都删除）→ 保持当前，工作目录不动。
        if (sameEntry(currentFiles, givenFiles, path)) {
            continue;
        }

        // 规则 8：两边以不同方式修改 → 冲突。
        plan.conflicts.push_back(path);
    }

    return plan;
}

bool MergeService::hasUntrackedFileInTheWay(const Commit& current,
                                            const Plan& plan) const {
    // merge 开始时暂存区必须为空（命令层已检查），这里再读一次只为表达
    // “已暂存待添加的路径不算未跟踪”这一规则。
    const StagingArea index = repository_.readIndex();
    const Commit::FileSnapshot& currentFiles = current.getFiles();

    std::vector<std::string> affected = plan.writes;
    affected.insert(affected.end(), plan.conflicts.begin(), plan.conflicts.end());

    for (const std::string& path : affected) {
        if (hasEntry(currentFiles, path)) {
            continue;  // 当前提交跟踪：覆盖是允许的
        }
        if (index.isStagedAddition(path)) {
            continue;  // 已暂存待添加：不算未跟踪
        }
        if (!tree_.isFile(path)) {
            continue;  // 工作目录没有该文件
        }
        if (repository_.isIgnored(path)) {
            continue;  // 被 ignore 的未跟踪文件允许被覆盖
        }
        return true;
    }
    return false;
}

Commit::FileSnapshot MergeService::apply(const Commit& current,
                                         const Commit& given,
                                         const Plan& plan) const {
    // 1. 规则 1/5：把给定版本的 Blob 写进工作目录。
    for (const std::string& path : plan.writes) {
        const Blob blob = repository_.readBlob(plan.result.at(path));
        tree_.writeFile(path, blob.getContents());
    }

    // 2. 规则 6：删除当前分支独有、给定分支已删除的文件。
    for (const std::string& path : plan.deletes) {
        tree_.removeFile(path);
    }

    // 3. 规则 8：生成冲突内容，写工作目录并作为新 Blob 存入对象库，
    //    合并提交会引用这个 Blob（因此冲突内容也进入历史）。
    Commit::FileSnapshot result = plan.result;
    for (const std::string& path : plan.conflicts) {
        const std::string merged = buildConflictContents(
            readSnapshotFile(current.getFiles(), path),
            readSnapshotFile(given.getFiles(), path));
        result[path] = repository_.objects().write(Blob(merged));
        tree_.writeFile(path, merged);
    }
    return result;
}

std::string MergeService::readSnapshotFile(const Commit::FileSnapshot& files,
                                           const std::string& path) const {
    const Commit::FileSnapshot::const_iterator it = files.find(path);
    if (it == files.end()) {
        return std::string();  // 已删除的一侧按空内容处理
    }
    return repository_.readBlob(it->second).getContents();
}
