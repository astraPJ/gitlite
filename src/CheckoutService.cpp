#include "../include/CheckoutService.h"

#include "../include/Blob.h"
#include "../include/Repository.h"
#include "../include/StagingArea.h"
#include "../include/WorkingTree.h"

CheckoutService::CheckoutService(const Repository& repository,
                                 const WorkingTree& tree)
    : repository_(repository), tree_(tree) {}

bool CheckoutService::hasUntrackedFileInTheWay(const Commit& current,
                                               const Commit& target) const {
    const StagingArea index = repository_.readIndex();
    const Commit::FileSnapshot& currentFiles = current.getFiles();

    // 只有“目标要写入、当前又不跟踪”的路径才可能是未跟踪文件挡路。
    for (const auto& entry : target.getFiles()) {
        const std::string& filename = entry.first;

        if (currentFiles.count(filename) != 0) {
            continue;  // 当前提交跟踪：直接被目标版本覆盖是允许的
        }
        if (index.isStagedAddition(filename)) {
            continue;  // 已暂存待添加：不算未跟踪
        }
        if (!tree_.isFile(filename)) {
            continue;  // 工作目录没有这个文件，没有东西会被覆盖
        }
        if (repository_.isIgnored(filename)) {
            continue;  // README 允许忽略的未跟踪文件被目标版本覆盖
        }
        return true;
    }
    return false;
}

void CheckoutService::switchToSnapshot(const Commit& current,
                                       const Commit& target) const {
    const Commit::FileSnapshot& targetFiles = target.getFiles();
    const Commit::FileSnapshot& currentFiles = current.getFiles();

    // 1. 目标提交跟踪的文件：用目标版本覆盖（Blob 一般是共享的，不复制内容）。
    for (const auto& entry : targetFiles) {
        const Blob blob = repository_.readBlob(entry.second);
        tree_.writeFile(entry.first, blob.getContents());
    }

    // 2. 当前提交跟踪、但目标提交不跟踪的文件：从工作目录删除。
    for (const auto& entry : currentFiles) {
        if (targetFiles.count(entry.first) != 0) {
            continue;
        }
        tree_.removeFile(entry.first);
    }
}

bool CheckoutService::checkoutFile(const Commit& commit,
                                   const std::string& filename) const {
    const Commit::FileSnapshot& files = commit.getFiles();
    const Commit::FileSnapshot::const_iterator it = files.find(filename);
    if (it == files.end()) {
        // 先查快照再读 Blob：文件不存在时绝不能留下半个文件。
        return false;
    }

    const Blob blob = repository_.readBlob(it->second);
    tree_.writeFile(filename, blob.getContents());
    return true;
}
