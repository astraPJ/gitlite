#include "../include/SomeObj.h"

#include <ctime>

#include "../include/Blob.h"
#include "../include/Commit.h"
#include "../include/Repository.h"
#include "../include/StagingArea.h"
#include "../include/Utils.h"

/**
 * 命令门面的实现文件。
 *
 * Subtask1 的 init/add/commit/rm 已经实现，分层如下：
 *   - SomeObj：检查规范要求的错误顺序、打印错误消息、调用 Repository；
 *   - Repository：HEAD、分支/标签引用、暂存区、对象库的持久化状态；
 *   - StagingArea：index 的数据结构与序列化；
 *   - ObjectStore/Blob/Commit：不可变对象。
 *
 * 其余命令（log/tag/status/checkout/reset/merge/remote/diff/show）仍是骨架，
 * 实现时沿用同样的分工：命令层处理输出，Repository 提供状态访问。
 */
SomeObj::SomeObj() {}

// ---------------- Subtask 1：init / add / commit / rm ----------------

void SomeObj::init() {
    // init 是唯一不需要事先位于已初始化仓库的命令。
    // 如果 .gitlite 已经存在（目录或同名文件），不得覆盖。
    if (Utils::exists(Repository::getGitliteDir())) {
        Utils::exitWithMessage(
            "A Gitlite version-control system already exists in the "
            "current directory.");
    }
    Repository repository;
    repository.initialize();
}

void SomeObj::add(const std::string& filename) {
    // 文件不存在优先于 ignore 等所有其他判断。
    if (!Utils::isFile(filename)) {
        Utils::exitWithMessage("File does not exist.");
    }

    Repository repository;
    const Commit head = repository.getHeadCommit();
    StagingArea index = repository.readIndex();

    const bool tracked = head.getFiles().count(filename) != 0;
    const bool staged = index.isStagedAddition(filename)
                        || index.isStagedRemoval(filename);

    // 被 ignore 的未跟踪、未暂存文件：静默成功，但不加入暂存区。
    // 已被当前提交跟踪或已经暂存的文件不受 ignore 影响。
    if (!tracked && !staged && repository.isIgnored(filename)) {
        return;
    }

    // add 保存的是“执行 add 这一刻”的内容；写成 Blob 后由 index 记录 id。
    const Blob blob(Utils::readContentsAsString(filename));
    const std::string blobId = repository.objects().write(blob);

    if (tracked && head.getFiles().at(filename) == blobId) {
        // 工作文件与当前提交完全一致：清除暂存区的添加和删除标记。
        // 这条规则优先级最高，覆盖“修改后又改回去”“删除后又恢复”等情况。
        index.unstage(filename);
    } else {
        // 新增或修改：记录新内容，并清除可能存在的删除标记。
        index.stageAddition(filename, blobId);
    }
    repository.writeIndex(index);
}

void SomeObj::commit(const std::string& message) {
    // 空消息优先于“没有暂存内容”检查。
    if (message.empty()) {
        Utils::exitWithMessage("Please enter a commit message.");
    }

    Repository repository;
    StagingArea index = repository.readIndex();
    if (!index.hasStagedChanges()) {
        Utils::exitWithMessage("No changes added to the commit.");
    }

    // 新提交先继承父提交的完整快照，再应用暂存区的删除和添加。
    const std::string parentId = repository.getHeadCommitId();
    const Commit parent = repository.readCommit(parentId);
    Commit::FileSnapshot snapshot = parent.getFiles();

    for (const std::string& name : index.getRemovals()) {
        snapshot.erase(name);
    }
    for (const auto& entry : index.getAdditions()) {
        snapshot[entry.first] = entry.second;
    }

    // 提交使用 add 时保存的 Blob，而不是此刻工作目录中的内容；
    // 时间取当前 Unix 秒，日志格式化留给以后的 log 命令。
    const Commit newCommit(snapshot, std::vector<std::string>(1, parentId),
                           message, std::time(nullptr));
    const std::string newCommitId = repository.objects().write(newCommit);

    // 只移动当前分支，HEAD 仍然指向它；最后清空暂存区。
    repository.advanceCurrentBranch(newCommitId);
    repository.writeIndex(StagingArea());
}

void SomeObj::rm(const std::string& filename) {
    Repository repository;
    const Commit head = repository.getHeadCommit();
    StagingArea index = repository.readIndex();

    const bool tracked = head.getFiles().count(filename) != 0;
    if (tracked) {
        // 当前提交跟踪它：标记为待删除，并在工作文件仍存在时删除。
        index.stageRemoval(filename);
        if (Utils::isFile(filename)) {
            Utils::restrictedDelete(filename);
        }
    } else if (index.isStagedAddition(filename)) {
        // 只是暂存待添加、还没被提交跟踪：只取消暂存，保留工作文件。
        index.unstage(filename);
    } else {
        Utils::exitWithMessage("No reason to remove the file.");
    }
    repository.writeIndex(index);
}

// ---------------- Subtask 2：log / global-log / tag ----------------

void SomeObj::log() {
    // TODO: 从当前提交沿第一个父提交打印日志
}

void SomeObj::globalLog() {
    // TODO: 从所有本地分支、远程跟踪分支和标签出发，输出全部可达提交并按规范排序
}

void SomeObj::listTags() {
    // TODO: 按字典序打印所有标签及其目标提交 id
}

void SomeObj::tag(const std::string&) {
    // TODO: 为当前提交创建轻量标签
}

void SomeObj::tag(const std::string&, const std::string&) {
    // TODO: 为指定提交或标签所指提交创建轻量标签
}

// ---------------- Subtask 3：status / branch / rm-branch ----------------

void SomeObj::status() {
    // TODO: 显示分支、暂存区、未暂存修改与未跟踪文件
}

void SomeObj::branch(const std::string&) {
    // TODO: 新建指向当前提交的分支，不切换
}

void SomeObj::rmBranch(const std::string&) {
    // TODO: 删除分支指针，不删除其提交
}

// ---------------- Subtask 4：checkout / reset ----------------

void SomeObj::checkoutBranch(const std::string&) {
    // TODO: 切换到指定分支
}

void SomeObj::checkoutFile(const std::string&) {
    // TODO: 用当前提交中的版本覆盖工作目录中的文件
}

void SomeObj::checkoutFileInCommit(const std::string&, const std::string&) {
    // TODO: 用指定 revision 的版本覆盖工作文件，支持标签与 id 缩写
}

void SomeObj::reset(const std::string&) {
    // TODO: 解析 revision，检出指定提交并移动当前分支头
}

// ---------------- Subtask 5：merge ----------------

void SomeObj::merge(const std::string&) {
    // TODO: 将指定分支合并到当前分支
}

// ---------------- Bonus-1：add-remote / rm-remote / push / fetch / pull ----------------

void SomeObj::addRemote(const std::string&, const std::string&) {
    // TODO: 保存远程仓库地址
}

void SomeObj::rmRemote(const std::string&) {
    // TODO: 删除远程仓库信息
}

void SomeObj::push(const std::string&, const std::string&) {
    // TODO: 将当前分支的提交推送到远程分支
}

void SomeObj::fetch(const std::string&, const std::string&) {
    // TODO: 将远程分支的提交与 blob 复制到本地
}

void SomeObj::pull(const std::string&, const std::string&) {
    // TODO: fetch 后将取回的分支合并到当前分支
}

// ---------------- Bonus-2：diff / show ----------------

void SomeObj::diff() {
    // TODO: 比较当前提交与工作目录并输出差异，无差异时不输出
}

void SomeObj::diffWithCommit(const std::string&) {
    // TODO: 解析 revision，比较指定提交与工作目录，无差异时不输出
}

void SomeObj::diffBetween(const std::string&, const std::string&) {
    // TODO: 解析两个 revision 并比较对应提交，无差异时不输出
}

void SomeObj::show() {
    // TODO: 显示当前提交及其相对第一父提交的差异
}

void SomeObj::show(const std::string&) {
    // TODO: 显示指定提交或标签及其相对第一父提交的差异
}
