#include "../include/SomeObj.h"

#include <algorithm>
#include <ctime>
#include <iostream>
#include <set>
#include <vector>

#include "../include/Blob.h"
#include "../include/CheckoutService.h"
#include "../include/Commit.h"
#include "../include/CommitFormatter.h"
#include "../include/DiffService.h"
#include "../include/MergeService.h"
#include "../include/Repository.h"
#include "../include/StagingArea.h"
#include "../include/StatusReport.h"
#include "../include/Utils.h"
#include "../include/WorkingTree.h"

/**
 * 命令门面的实现文件。
 *
 * Subtask1（init/add/commit/rm）、Subtask2（log/global-log/tag）、
 * Subtask3（status/branch/rm-branch）、Subtask4（checkout/reset）、
 * Subtask5（merge）与 Bonus-2（diff/show）已经实现，分层如下：
 *   - SomeObj：检查规范要求的错误顺序、打印错误消息、调用 Repository；
 *   - Repository：HEAD、分支/标签引用、暂存区、对象库的持久化状态；
 *   - StagingArea：index 的数据结构与序列化；
 *   - WorkingTree：工作目录的视图（枚举、读取、写入、内容哈希）；
 *   - StatusReport：status 的分类、排序与输出格式；
 *   - CheckoutService：切换快照（checkout/reset/快进共用）与单文件检出；
 *   - MergeService：找分割点、三路比较、冲突内容生成；
 *   - DiffService：按行 LCS 生成 unified diff 文本；
 *   - IgnoreRules：.gitliteignore 的解析与匹配；
 *   - CommitFormatter：把 Commit 渲染成 log/global-log 的文本格式；
 *   - ObjectStore/Blob/Commit：不可变对象。
 *
 * 其余命令（Bonus-1 的 remote 系列）仍是骨架，
 * 实现时沿用同样的分工：命令层处理输出，Repository 提供状态访问。
 */
namespace {

/**
 * show 的公共实现：先按 log 的单条格式输出提交（含 Merge: 行与末尾空行），
 * 再输出该提交相对第一个父提交的差异。
 * 初始提交没有父提交，按 README 视为与空快照比较；合并提交只比较第一个父。
 */
void printCommitWithDiff(const Repository& repository, const Commit& commit) {
    std::cout << CommitFormatter::formatEntry(commit);

    Commit::FileSnapshot parentFiles;  // 默认空快照
    if (!commit.getParents().empty()) {
        parentFiles = repository.readCommit(commit.getParent(0)).getFiles();
    }
    std::cout << DiffService::diffSnapshots(repository, parentFiles,
                                            commit.getFiles());
}

} // namespace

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
    // 从当前分支头出发，只沿第一个父提交前进（log --first-parent）：
    // 合并提交的第二个父不会出现在普通 log 里。
    Repository repository;
    std::string commitId = repository.getHeadCommitId();

    std::set<std::string> visited;  // 防止损坏的提交图出现环
    while (!commitId.empty() && visited.insert(commitId).second) {
        const Commit commit = repository.readCommit(commitId);
        std::cout << CommitFormatter::formatEntry(commit);

        if (commit.getParents().empty()) {
            break;  // 初始提交
        }
        commitId = commit.getParent(0);
    }
}

void SomeObj::globalLog() {
    // global-log 类似 git log --all：
    //   1. 从所有本地分支、标签、远程跟踪引用出发；
    //   2. 沿每个提交的全部父提交做图遍历（合并提交的两个父都要走）；
    //   3. 按提交去重后，按“时间从新到旧、同时间按 id 字典序升序”输出。
    Repository repository;

    std::vector<std::string> pending = repository.getAllRefCommitIds();
    std::set<std::string> visited;
    std::vector<Commit> commits;

    while (!pending.empty()) {
        const std::string commitId = pending.back();
        pending.pop_back();
        if (!visited.insert(commitId).second) {
            continue;
        }

        const Commit commit = repository.readCommit(commitId);
        for (const std::string& parent : commit.getParents()) {
            pending.push_back(parent);
        }
        commits.push_back(commit);
    }

    std::sort(commits.begin(), commits.end(),
              [](const Commit& left, const Commit& right) {
                  if (left.getTimestamp() != right.getTimestamp()) {
                      return left.getTimestamp() > right.getTimestamp();
                  }
                  // 同一秒内创建的提交很多，必须用完整 id 做确定性排序。
                  return left.getId() < right.getId();
              });

    for (const Commit& commit : commits) {
        std::cout << CommitFormatter::formatEntry(commit);
    }
}

void SomeObj::listTags() {
    // tag 不带参数：按标签名字典序列出 "标签名 完整提交 id"。
    // Repository::listTags 用 std::map 的 key 顺序返回，已经有序。
    Repository repository;
    for (const std::string& name : repository.listTags()) {
        std::cout << name << ' ' << repository.getTagCommitId(name) << '\n';
    }
}

void SomeObj::tag(const std::string& name) {
    // 轻量标签：只是 refs/tags/<name> -> 当前头提交 id，不产生任何对象。
    Repository repository;
    if (repository.tagExists(name)) {
        Utils::exitWithMessage("A tag with that name already exists.");
    }
    repository.setTagCommitId(name, repository.getHeadCommitId());
}

void SomeObj::tag(const std::string& name, const std::string& revision) {
    Repository repository;
    if (repository.tagExists(name)) {
        Utils::exitWithMessage("A tag with that name already exists.");
    }

    // revision 可以是完整 id、任意长度 id 前缀或已有标签名；
    // 精确标签名优先于 id 前缀（规则集中在 Repository::tryResolveCommit）。
    std::string targetCommitId;
    if (!repository.tryResolveCommit(revision, targetCommitId)) {
        Utils::exitWithMessage("No commit with that id exists.");
    }
    repository.setTagCommitId(name, targetCommitId);
}

// ---------------- Subtask 3：status / branch / rm-branch ----------------

void SomeObj::status() {
    // status 只读：Repository 提供提交/暂存区/分支，WorkingTree 提供工作目录视图，
    // StatusReport 负责分类、排序和唯一一处输出格式。
    Repository repository;
    const WorkingTree tree;
    std::cout << StatusReport::build(repository, tree).render();
}

void SomeObj::branch(const std::string& name) {
    // 名字格式（含 '/'、'\'、首字符等）已由 main.cpp 统一检查，
    // 这里只剩下“同名分支是否已存在”这一条命令自身的失败情况。
    Repository repository;
    if (repository.branchExists(name)) {
        Utils::exitWithMessage("A branch with that name already exists.");
    }
    // branch 只新增一个指向当前头提交的引用，不切换 HEAD、不动工作目录与暂存区。
    repository.setBranchCommitId(name, repository.getHeadCommitId());
}

void SomeObj::rmBranch(const std::string& name) {
    Repository repository;
    // 检查顺序与 README 一致：先“分支不存在”，再“不能删除当前分支”。
    if (!repository.branchExists(name)) {
        Utils::exitWithMessage("A branch with that name does not exist.");
    }
    if (repository.getCurrentBranch() == name) {
        Utils::exitWithMessage("Cannot remove the current branch.");
    }
    // 只删除引用；该分支之前的提交和 Blob 仍留在对象库中。
    repository.removeBranch(name);
}

// ---------------- Subtask 4：checkout / reset ----------------

void SomeObj::checkoutBranch(const std::string& branchName) {
    Repository repository;
    // 检查顺序与 README 一致：分支不存在 → 已在当前分支 → 未跟踪文件挡路。
    if (!repository.branchExists(branchName)) {
        Utils::exitWithMessage("No such branch exists.");
    }
    if (repository.getCurrentBranch() == branchName) {
        // 特别地：这里必须在任何状态修改之前退出，暂存区不能被清空。
        Utils::exitWithMessage("No need to checkout the current branch.");
    }

    const WorkingTree tree;
    const CheckoutService service(repository, tree);

    // 先读好两个快照：switchToSnapshot 只是“写工作目录”，不移动任何引用。
    const Commit current = repository.getHeadCommit();
    const Commit target =
        repository.readCommit(repository.getBranchCommitId(branchName));

    // 未跟踪文件检查只看目标提交要写入的路径，且是只读检查：
    // 失败时工作目录、HEAD、分支头、暂存区都不会变化。
    if (service.hasUntrackedFileInTheWay(current, target)) {
        Utils::exitWithMessage("There is an untracked file in the way; "
                               "delete it, or add and commit it first.");
    }

    // 成功切换：更新工作目录 → 清空暂存区 → 把 HEAD 指向目标分支。
    // 目标分支自己的头指针不动。
    service.switchToSnapshot(current, target);
    repository.writeIndex(StagingArea());
    repository.setCurrentBranch(branchName);
}

void SomeObj::checkoutFile(const std::string& filename) {
    // `checkout -- [文件名]`：只改这一个工作文件，不碰分支、HEAD 或暂存区。
    Repository repository;
    const WorkingTree tree;
    const CheckoutService service(repository, tree);

    const Commit head = repository.getHeadCommit();
    if (!service.checkoutFile(head, filename)) {
        Utils::exitWithMessage("File does not exist in that commit.");
    }
}

void SomeObj::checkoutFileInCommit(const std::string& revision,
                                   const std::string& filename) {
    // `checkout [revision] -- [文件名]`：revision 支持标签、完整 id 和 id 前缀。
    Repository repository;
    std::string commitId;
    if (!repository.tryResolveCommit(revision, commitId)) {
        Utils::exitWithMessage("No commit with that id exists.");
    }

    const WorkingTree tree;
    const CheckoutService service(repository, tree);
    if (!service.checkoutFile(repository.readCommit(commitId), filename)) {
        Utils::exitWithMessage("File does not exist in that commit.");
    }
}

void SomeObj::reset(const std::string& revision) {
    // reset 本质上是“checkout 任意提交”，只是最后还要移动当前分支的头。
    Repository repository;
    std::string targetId;
    if (!repository.tryResolveCommit(revision, targetId)) {
        Utils::exitWithMessage("No commit with that id exists.");
    }

    const WorkingTree tree;
    const CheckoutService service(repository, tree);

    const Commit current = repository.getHeadCommit();
    const Commit target = repository.readCommit(targetId);

    if (service.hasUntrackedFileInTheWay(current, target)) {
        Utils::exitWithMessage("There is an untracked file in the way; "
                               "delete it, or add and commit it first.");
    }

    // 与 checkout 分支不同：HEAD 不换分支，只把当前分支的头移到目标提交。
    service.switchToSnapshot(current, target);
    repository.writeIndex(StagingArea());
    repository.setBranchCommitId(repository.getCurrentBranch(), targetId);
}

// ---------------- Subtask 5：merge ----------------

void SomeObj::merge(const std::string& branchName) {
    Repository repository;

    // 失败检查顺序与 README 完全一致：
    // 已暂存变化 → 分支不存在 → 与自身合并 → 未跟踪文件挡路。
    // 前三条都在任何修改之前完成。
    if (repository.readIndex().hasStagedChanges()) {
        Utils::exitWithMessage("You have uncommitted changes.");
    }
    if (!repository.branchExists(branchName)) {
        Utils::exitWithMessage("A branch with that name does not exist.");
    }

    const std::string currentBranch = repository.getCurrentBranch();
    if (currentBranch == branchName) {
        Utils::exitWithMessage("Cannot merge a branch with itself.");
    }

    const Commit current = repository.getHeadCommit();
    const Commit given =
        repository.readCommit(repository.getBranchCommitId(branchName));

    const WorkingTree tree;
    MergeService mergeService(repository, tree);
    const CheckoutService checkoutService(repository, tree);

    const std::string splitId = mergeService.findSplitPoint(current, given);

    // 给定分支是当前分支的祖先：什么都不改，也不做未跟踪文件检查。
    if (splitId == given.getId()) {
        Utils::exitWithMessage(
            "Given branch is an ancestor of the current branch.");
    }

    // 分割点就是当前分支头：快进，不产生新提交。
    if (splitId == current.getId()) {
        if (checkoutService.hasUntrackedFileInTheWay(current, given)) {
            Utils::exitWithMessage("There is an untracked file in the way; "
                                   "delete it, or add and commit it first.");
        }
        // 快进 = 检出给定分支头的完整快照 + 移动当前分支指针（HEAD 不动）。
        checkoutService.switchToSnapshot(current, given);
        repository.writeIndex(StagingArea());
        repository.setBranchCommitId(currentBranch, given.getId());
        std::cout << "Current branch fast-forwarded.\n";
        return;
    }

    // 普通合并：先只读地算出方案，再做未跟踪检查，检查通过后才动文件。
    const Commit base = repository.readCommit(splitId);
    const MergeService::Plan plan =
        mergeService.planMerge(base, current, given);

    if (mergeService.hasUntrackedFileInTheWay(current, plan)) {
        Utils::exitWithMessage("There is an untracked file in the way; "
                               "delete it, or add and commit it first.");
    }

    const Commit::FileSnapshot mergedSnapshot =
        mergeService.apply(current, given, plan);

    // 合并提交：第一父是合并前的当前分支头，第二父是给定分支头。
    // 即使快照与当前提交完全相同也必须创建提交。
    const Commit mergeCommit(
        mergedSnapshot,
        std::vector<std::string>{current.getId(), given.getId()},
        "Merged " + branchName + " into " + currentBranch + ".",
        std::time(nullptr));
    const std::string mergeCommitId = repository.objects().write(mergeCommit);

    repository.advanceCurrentBranch(mergeCommitId);
    repository.writeIndex(StagingArea());

    // 冲突信息输出到终端；它并不是错误，命令仍然成功。
    if (!plan.conflicts.empty()) {
        std::cout << "Encountered a merge conflict.\n";
    }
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
    // 当前提交与工作目录比较；暂存区被忽略。
    Repository repository;
    const WorkingTree tree;
    const Commit head = repository.getHeadCommit();
    std::cout << DiffService::diffAgainstWorkingTree(repository,
                                                     head.getFiles(), tree);
}

void SomeObj::diffWithCommit(const std::string& revision) {
    Repository repository;
    std::string commitId;
    if (!repository.tryResolveCommit(revision, commitId)) {
        Utils::exitWithMessage("No commit with that id exists.");
    }

    const WorkingTree tree;
    const Commit oldCommit = repository.readCommit(commitId);
    std::cout << DiffService::diffAgainstWorkingTree(
        repository, oldCommit.getFiles(), tree);
}

void SomeObj::diffBetween(const std::string& revision1,
                          const std::string& revision2) {
    // 任一 revision 解析失败都报同一条错误；按参数顺序检查。
    Repository repository;
    std::string oldId;
    std::string newId;
    if (!repository.tryResolveCommit(revision1, oldId)) {
        Utils::exitWithMessage("No commit with that id exists.");
    }
    if (!repository.tryResolveCommit(revision2, newId)) {
        Utils::exitWithMessage("No commit with that id exists.");
    }

    const Commit oldCommit = repository.readCommit(oldId);
    const Commit newCommit = repository.readCommit(newId);
    std::cout << DiffService::diffSnapshots(repository, oldCommit.getFiles(),
                                            newCommit.getFiles());
}

void SomeObj::show() {
    Repository repository;
    printCommitWithDiff(repository, repository.getHeadCommit());
}

void SomeObj::show(const std::string& revision) {
    Repository repository;
    std::string commitId;
    if (!repository.tryResolveCommit(revision, commitId)) {
        Utils::exitWithMessage("No commit with that id exists.");
    }
    printCommitWithDiff(repository, repository.readCommit(commitId));
}
