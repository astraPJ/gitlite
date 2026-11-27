#ifndef STAGING_AREA_H
#define STAGING_AREA_H

#include <cstddef>
#include <map>
#include <set>
#include <string>

/**
 * StagingArea：暂存区（对应真实 git 的 index）。
 *
 * 暂存区保存的是“下一次 commit 的增量”，而不是文件内容本身：
 *   - additions_：文件名 -> Blob id，表示该文件被 add/修改，提交时用这个 Blob；
 *   - removals_ ：文件名集合，表示该文件被 rm，提交时从快照里删掉。
 *
 * 为什么不直接存文件内容？
 * add 时内容已经写进对象库成为不可变的 Blob，index 只记 id 即可：
 *   - 避免同一份内容在 index 和 objects 里存两遍；
 *   - 保证 commit 使用的是 add 那一刻的内容（而不是 commit 时工作目录的内容）；
 *   - 多个文件内容相同时自然共享同一个 Blob。
 *
 * 同一个文件不能同时出现在 additions_ 和 removals_ 中。stageAddition() 会
 * 清掉删除标记，stageRemoval() 会清掉添加标记，unstage() 两者都清。
 *
 * 持久化位置：.gitlite/index；格式见 serialize()。
 */
class StagingArea {
public:
    /// 文件名 -> Blob id。std::map 保证序列化顺序确定。
    using Additions = std::map<std::string, std::string>;
    /// 待删除的文件名集合。
    using Removals = std::set<std::string>;

    /// 是否有任何待提交的变化。
    bool hasStagedChanges() const;

    bool isStagedAddition(const std::string& filename) const;
    bool isStagedRemoval(const std::string& filename) const;

    /// 暂存一个新增/修改：记下文件名对应的 Blob id，并清除同名的删除标记。
    void stageAddition(const std::string& filename, const std::string& blobId);

    /// 暂存一个删除：标记文件名，并清除同名的添加标记。
    void stageRemoval(const std::string& filename);

    /// 同时清除该文件的添加和删除标记（add 发现文件与当前提交相同时使用）。
    void unstage(const std::string& filename);

    /// 清空整个暂存区（commit/checkout/reset 成功后使用）。
    void clear();

    const Additions& getAdditions() const { return additions_; }
    const Removals& getRemovals() const { return removals_; }

    /**
     * 序列化为文本，每行一条：
     *     add <40 位 blob id> <文件名>
     *     remove <文件名>
     * 先按文件名输出 additions，再按文件名输出 removals；因为用的是 map/set，
     * 顺序只取决于文件名，不会出现“同样状态序列化出不同字节”的问题。
     */
    std::string serialize() const;

    /**
     * 从 .gitlite/index 的文本恢复。
     * 格式错误（未知标记、长度不够、id 非法）时抛 GitliteException。
     */
    static StagingArea deserialize(const std::string& data);

private:
    Additions additions_;
    Removals removals_;
};

#endif // STAGING_AREA_H
