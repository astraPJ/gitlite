#ifndef OBJECT_STORE_H
#define OBJECT_STORE_H

#include <cstddef>
#include <string>
#include <vector>

#include "Blob.h"
#include "Commit.h"

/**
 * ObjectStore：.gitlite/objects 目录的封装，也就是截图里那个“仓库管理员”。
 *
 * 一、它在整个项目中的位置
 *
 *   工作文件 ──读字节──> Blob ──serialize()──> ObjectStore::write ──> objects/<blob id>
 *                                                                          ▲
 *   Commit（文件名 -> blob id）──serialize()─────────────────────────────────┘
 *      ▲
 *   分支 / HEAD（尚未实现）：只保存 commit id
 *
 * 这一层只负责“对象的持久化”，不知道分支、标签、暂存区，也不做历史遍历。
 * 以后的命令各司其职：
 *   - init/add/commit：构造 Blob/Commit 并调用 write；
 *   - log/checkout/merge：调用 readCommit/readBlob，再按父提交/快照关系遍历；
 *   - push/fetch：用 getAllIds + contains 在两个对象库之间复制对象。
 *
 * 二、持久化布局（扁平，一个对象一个文件）
 *
 *     .gitlite/objects/<40 位对象 id>
 *
 * 文件名就是 id，文件内容就是对象的序列化字节串。Blob 和 Commit 混在同一个目录
 * （和真实 git 的 loose object 一样），靠对象头里的 "blob "/"commit " 区分类型。
 * 这种布局简单、便于整体复制；如果以后对象数量很大，只需把 pathOf 改成
 * "ab/cdef..." 两级目录，并让 getAllIds 递归，对外接口不变。
 *
 * 三、为什么历史不可变
 * 写入时先序列化、再算 SHA-1：id 既是文件名也是内容指纹。
 * 如果同名文件已存在，说明相同内容已经存过，直接返回 id，绝不覆盖。因此：
 *   - 重复 add 同一个文件不会产生第二个 Blob；
 *   - 已写入的历史对象无法在不改变 id 的情况下被修改；
 *   - 复制对象库只需要拷贝这些文件（远程 push/fetch 会用到）。
 * 这里说的“不可改”是程序层面的：本类不会覆盖旧文件；如果有人手动修改，
 * 读取时会重新计算 SHA-1，发现内容与文件名不匹配就抛异常。
 *
 * 四、读写流程概要
 *   write：serialize() -> SHA-1 -> 已存在？返回 : 建目录 -> 写 .tmp -> rename
 *   read ：校验 id -> 读文件 -> 重新哈希比对 -> 检查类型头 -> deserialize
 *
 * 本类不打印任何东西、不调用 exit，出错抛 GitliteException；
 * 命令层再决定是否转成规范要求的错误信息。
 */
class ObjectStore {
public:
    /**
     *        对象库目录，默认 ".gitlite/objects"。
     *        测试时可以指向任意临时目录；命令层应传
     *        Utils::join(Repository::getGitliteDir(), "objects")。
     *
     * 构造函数只保存路径，不创建目录：像 log 这种只读命令不应该产生副作用，
     * 目录在第一次 write 时懒创建。
     */
    explicit ObjectStore(const std::string& directory = ".gitlite/objects");

    const std::string& getDirectory() const { return directory_; }

    /**
     * 写入任意 GitObject（Blob 或 Commit），返回其 id。
     *
     * 流程：serialize -> SHA-1 -> 已存在则直接返回 -> 建目录 ->
     * 写 <id>.tmp -> rename 成 <id>。
     * 已存在时不覆盖，重复写入是幂等的；先写临时文件再改名，避免中途失败
     * 留下一个“看起来合法、内容却残缺”的对象文件。
     */
    std::string write(const GitObject& object);

    /**
     * 按 id 读取 Blob / Commit。
     * 会校验 id 格式、文件存在、内容哈希、对象类型；任何一项不对都抛
     * GitliteException，不会返回错误类型或损坏的数据。
     */
    Blob readBlob(const std::string& id) const;
    Commit readCommit(const std::string& id) const;

    /**
     * 返回对象的类型名："blob" 或 "commit"。
     * revision 前缀可能同时匹配 Blob 和 Commit（例如某个短前缀恰好命中两者），
     * 解析提交 id 时必须先用它过滤掉 Blob。
     * 对象不存在、内容损坏或类型头未知时抛 GitliteException。
     */
    std::string getType(const std::string& id) const;

    /// 对象是否已经在库中。id 非法时直接返回 false，不会拼出越界路径。
    bool contains(const std::string& id) const;

    /**
     * 列出库中全部对象 id（Blob 和 Commit 混在一起），按字典序排列。
     * 用于远程 push/fetch 的整体复制，也可用于测试和调试；
     * 注意“枚举全部提交对象”不等于“从分支/标签出发找可达提交”，
     * 后者是 global-log 命令自己的任务。
     */
    std::vector<std::string> getAllIds() const;

    /**
     * 列出以 prefix 开头的对象 id，按字典序排列。
     *
     * 这是以后 revision 解析的底层原语：tag/checkout/reset/diff/show 需要
     * “完整 id 或任意长度前缀”。多个匹配时取哪一个、标签名优先等规则
     * 由命令层根据 README 决定，本方法只负责返回全部候选。
     * 空前缀会返回全部对象；prefix 超过 40 位直接返回空。
     */
    std::vector<std::string> findIdsByPrefix(const std::string& prefix) const;

    /**
     * 对象文件的完整路径。
     * 先校验 id 是 40 位十六进制再拼路径，防止 "../../etc/passwd" 这类
     * 输入把读写操作引到对象库外面；id 非法时抛 GitliteException。
     */
    std::string pathOf(const std::string& id) const;

    /// 转发给 GitObject::isValidId，调用方不必再包含 GitObject 头。
    static bool isValidId(const std::string& id) {
        return GitObject::isValidId(id);
    }

private:
    /**
     * 读取对象的原始序列化字节。
     * 做三件事：校验 id 并定位文件、确认文件存在、读出内容后重新计算 SHA-1
     * 与文件名比对。最后一步是完整性校验：文件被篡改或磁盘损坏时抛
     * "corrupt object"，而不是把坏数据当成历史返回。
     */
    std::string readSerialized(const std::string& id) const;

    // 对象库目录，例如 ".gitlite/objects"。
    std::string directory_;
};

#endif // OBJECT_STORE_H
