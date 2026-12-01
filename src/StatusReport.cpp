#include "../include/StatusReport.h"

#include <set>

#include "../include/Commit.h"
#include "../include/Repository.h"
#include "../include/StagingArea.h"
#include "../include/WorkingTree.h"

StatusReport StatusReport::build(const Repository& repository,
                                const WorkingTree& tree) {
    StatusReport report;

    // ---- 1. 分支：本地分支 + 远程跟踪分支，Repository 已按显示名字典序返回 ----
    report.branches_ = repository.listBranchLabels();
    report.currentBranch_ = repository.getCurrentBranch();

    // ---- 2. 暂存区的两个小节 ----
    // additions_ 是 std::map、removals_ 是 std::set，迭代顺序即文件名字典序。
    const StagingArea index = repository.readIndex();
    for (const auto& entry : index.getAdditions()) {
        report.stagedFiles_.push_back(entry.first);
    }
    for (const std::string& filename : index.getRemovals()) {
        report.removedFiles_.push_back(filename);
    }

    // ---- 3. 未暂存的修改 ----
    // 候选路径 = 当前提交跟踪的 ∪ 暂存待添加的 ∪ 暂存待删除的；
    // 用 std::set 去重并按文件名排序，保证每个路径只出现一次。
    const Commit head = repository.getHeadCommit();
    const Commit::FileSnapshot& tracked = head.getFiles();

    std::set<std::string> candidates;
    for (const auto& entry : tracked) {
        candidates.insert(entry.first);
    }
    for (const auto& entry : index.getAdditions()) {
        candidates.insert(entry.first);
    }
    for (const std::string& filename : index.getRemovals()) {
        candidates.insert(filename);
    }

    for (const std::string& filename : candidates) {
        // 已暂存待删除：工作文件若还在，它是“重建的未跟踪文件”，不在这里报告；
        // 若确实已不存在，删除已经暂存，也不需要再报告“未暂存删除”。
        if (index.isStagedRemoval(filename)) {
            continue;
        }

        // 选择比较基准：暂存过就和暂存内容比，否则和当前提交比。
        std::string baseBlobId;
        if (index.isStagedAddition(filename)) {
            baseBlobId = index.getAdditions().at(filename);
        } else if (tracked.count(filename) != 0) {
            baseBlobId = tracked.at(filename);
        } else {
            continue;  // 理论上不会出现：既没暂存也不被跟踪
        }

        if (!tree.isFile(filename)) {
            report.modifications_.push_back(
                Modification{filename, DELETED});
        } else if (tree.blobIdOf(filename) != baseBlobId) {
            report.modifications_.push_back(
                Modification{filename, MODIFIED});
        }
    }

    // ---- 4. 未跟踪文件 ----
    // 工作目录中既没有暂存待添加、也没有被当前提交“正常跟踪”的普通文件。
    for (const std::string& filename : tree.listFiles()) {
        if (index.isStagedAddition(filename)) {
            continue;
        }

        const bool trackedNow = tracked.count(filename) != 0;
        // README 的特殊情况：当前提交仍跟踪该路径，但删除已被暂存，
        // 随后工作目录又出现了同名文件 —— 它必须出现在 Untracked Files 里。
        const bool recreatedAfterStagedRemoval =
            trackedNow && index.isStagedRemoval(filename);

        if (trackedNow && !recreatedAfterStagedRemoval) {
            continue;  // 正常跟踪的文件不是未跟踪文件
        }

        // 被 ignore 的未跟踪文件不显示；但上述“重建文件”例外：
        // 当前提交仍跟踪该路径，即使名字匹配 ignore 规则也必须显示。
        if (!recreatedAfterStagedRemoval && repository.isIgnored(filename)) {
            continue;
        }

        report.untrackedFiles_.push_back(filename);
    }

    return report;
}

std::string StatusReport::render() const {
    // 小节之间输出一个空行；最后一个小节之后只保留行尾换行，不补空行。
    std::string out;

    out += "=== Branches ===\n";
    for (const std::string& branch : branches_) {
        if (branch == currentBranch_) {
            out += "*";
        }
        out += branch + "\n";
    }

    out += "\n=== Staged Files ===\n";
    for (const std::string& filename : stagedFiles_) {
        out += filename + "\n";
    }

    out += "\n=== Removed Files ===\n";
    for (const std::string& filename : removedFiles_) {
        out += filename + "\n";
    }

    out += "\n=== Modifications Not Staged For Commit ===\n";
    for (const Modification& modification : modifications_) {
        out += modification.filename;
        out += (modification.kind == DELETED) ? " (deleted)\n" : " (modified)\n";
    }

    out += "\n=== Untracked Files ===\n";
    for (const std::string& filename : untrackedFiles_) {
        out += filename + "\n";
    }

    return out;
}
