#ifndef REPOSITORY_H
#define REPOSITORY_H

#include <map>
#include <string>
#include <vector>

#include "ObjectStore.h"
#include "StagingArea.h"

/**
 * Repository：当前工作目录对应的 gitlite 仓库。
 *
 * 一、它负责什么
 * 这是“持久化状态”的统一入口，负责把下面几部分串起来：
 *   - HEAD：当前在哪个分支（.gitlite/HEAD，内容是 "ref: refs/heads/<分支>"）；
 *   - 引用：分支、标签、以后还有远程跟踪分支（.gitlite/refs，纯文本）；
 *   - 暂存区：下一次 commit 的增量（.gitlite/index）；
 *   - 对象库：Blob/Commit（.gitlite/objects，由 ObjectStore 管理）；
 *   - .gitliteignore：工作目录根目录的忽略规则（不属于仓库状态，每次现读）。
 *
 * 二、它不负责什么
 *   - 不解析命令行、不打印任何输出、不调用 exit；
 *   - 不实现 log/checkout/merge 等算法，只提供状态访问；
 *   - 不判断“该报哪句错误”，这些由 SomeObj 命令层决定。
 * 这样命令层只关心交互，Repository 只关心“仓库现在是什么状态”。
 *
 * 三、持久化布局（内部格式可自由设计，评测只看命令行为）
 *
 *     .gitlite/
 *     ├── HEAD      "ref: refs/heads/master\n"
 *     ├── refs      "refs/heads/master <40 位 id>\n"
 *     │             "refs/tags/v1 <40 位 id>\n"
 *     │             "refs/remotes/origin/master <40 位 id>\n"
 *     ├── index     "add <blob id> <文件名>\n" / "remove <文件名>\n"
 *     └── objects/  <40 位对象 id> 文件
 *
 * refs 采用单文件而不是“一个引用一个文件”，原因是分支/远程跟踪分支名可能含
 * '/'，用文件路径表达容易产生“分支 origin 与 origin/master”这类物理冲突；
 * 单文件以完整引用名为 key，天然避免该问题，也更容易原子地整体重写。
 *
 * 四、关键不变量
 *   - HEAD 始终指向一个存在的分支，该分支指向一个存在的提交（init 即建立）；
 *   - 引用里的 id 必须是 40 位十六进制；
 *   - index 中同一文件不能同时有 add 和 remove；
 *   - commit 只移动当前分支，checkout 只移动 HEAD，reset 才移动当前分支。
 */
class Repository {
public:
    /// 元数据目录名，即 ".gitlite"；main.cpp 的 checkCWD 依赖此方法。
    static std::string getGitliteDir();

    /// 绑定当前工作目录下的 .gitlite；构造函数只保存路径，不创建目录。
    Repository();

    bool isInitialized() const;

    /**
     * 初始化仓库：
     *   1. 建立 .gitlite/objects；
     *   2. 写入固定的初始提交（空快照、无父、时间戳 0、"initial commit"）；
     *   3. 建立 refs/heads/master 指向它；
     *   4. HEAD 指向 master；
     *   5. 建立空 index。
     * 调用前应确认仓库尚不存在（由 init 命令检查并报错）。
     */
    void initialize();

    // ---- 路径 ----
    std::string getObjectsDirectory() const;
    std::string getIndexPath() const;
    std::string getHeadPath() const;
    std::string getRefsPath() const;

    // ---- HEAD / 分支 / 标签 ----
    /// HEAD 指向的完整引用名，例如 "refs/heads/master"。
    std::string getHeadRefName() const;
    /// 当前分支名（去掉 "refs/heads/" 前缀）。
    std::string getCurrentBranch() const;
    /// gitlite checkout 不支持 detached HEAD，这里只改写 HEAD 文件。
    void setCurrentBranch(const std::string& branchName);
    /// 沿 HEAD -> 分支引用解析出当前提交 id。
    std::string getHeadCommitId() const;
    Commit getHeadCommit() const;
    /// commit 成功后把当前分支（不是 HEAD）前移到新提交。
    void advanceCurrentBranch(const std::string& commitId);

    bool branchExists(const std::string& branchName) const;
    std::string getBranchCommitId(const std::string& branchName) const;
    void setBranchCommitId(const std::string& branchName,
                           const std::string& commitId);
    /// 删除一个本地分支引用；不删除它指向的提交或对象。
    void removeBranch(const std::string& branchName);
    /// 所有本地分支名，按字典序（供 branch/checkout 使用）。
    std::vector<std::string> listBranches() const;
    /**
     * status 的 Branches 一节使用的显示名：本地分支 + 远程跟踪分支。
     * 本地分支显示为 "dev"，远程跟踪分支 refs/remotes/origin/master
     * 显示为 "origin/master"；合并后按显示名字典序排序。
     */
    std::vector<std::string> listBranchLabels() const;

    bool tagExists(const std::string& tagName) const;
    std::string getTagCommitId(const std::string& tagName) const;
    void setTagCommitId(const std::string& tagName,
                        const std::string& commitId);
    /// 所有标签名，按字典序（供 tag 命令使用）。
    std::vector<std::string> listTags() const;

    /**
     * 所有引用（本地分支、标签、远程跟踪分支）当前指向的提交 id。
     * 结果可能有重复（多个引用指向同一提交），由 global-log 自己用 set 去重。
     */
    std::vector<std::string> getAllRefCommitIds() const;

    /**
     * 按 README 的规则解析 revision：
     *   1. 与已有标签名完全相同时，优先解析为该标签的目标提交；
     *   2. 否则按“任意长度的提交 id 前缀”匹配，多个提交匹配时取 id 字典序最小者。
     * 只在 Commit 对象中匹配（前缀也可能命中 Blob，必须排除）。
     * 成功时写入 commitId 并返回 true；无法解析时返回 false，不打印、不抛业务错误。
     */
    bool tryResolveCommit(const std::string& revision,
                          std::string& commitId) const;

    // ---- 暂存区 ----
    StagingArea readIndex() const;
    void writeIndex(const StagingArea& index);

    // ---- 对象库 ----
    ObjectStore& objects();
    const ObjectStore& objects() const;
    Commit readCommit(const std::string& commitId) const;
    Blob readBlob(const std::string& blobId) const;

    // ---- ignore ----
    /// 每次调用都重新读取工作目录下的 .gitliteignore（README 要求）。
    bool isIgnored(const std::string& filename) const;

private:
    /// 读取 .gitlite/refs；文件不存在时返回空 map。
    std::map<std::string, std::string> readRefs() const;
    /// 以“临时文件 + rename”的方式原子重写 .gitlite/refs。
    void writeRefs(const std::map<std::string, std::string>& refs) const;

    /// 读整个文件；不存在时返回空串（用于 refs/index/HEAD 尚未建立的情况）。
    static std::string readFileOrEmpty(const std::string& path);
    /// 去掉末尾的 '\n'/'\r'，用于解析 HEAD 这种单行文件。
    static std::string trimLineEnding(const std::string& text);
    /// 先写 <path>.tmp 再改名，避免中途失败留下半个引用/index 文件。
    static void writeFileAtomically(const std::string& path,
                                    const std::string& content);

    ObjectStore objects_;
};

#endif // REPOSITORY_H
