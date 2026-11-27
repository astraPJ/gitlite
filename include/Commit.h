#ifndef COMMIT_H
#define COMMIT_H

#include <cstddef>
#include <ctime>
#include <map>
#include <string>
#include <vector>

#include "GitObject.h"

/**
 * Commit：一次提交的不可变快照，也是 git 历史图中的一个节点。
 *
 * 一个提交记录四样东西：
 *   - 完整文件快照：文件名 -> Blob id（std::map，按文件名升序）；
 *   - 父提交 id：初始提交 0 个，普通提交 1 个，合并提交 2 个。
 *     父提交的顺序有意义，第一个是执行合并时所在的分支；
 *   - 提交信息：可以包含换行、中文等任意字节；
 *   - 提交时间：Unix 时间戳（秒）。日志里的时区格式化是命令层的事，
 *     对象里只存秒数，避免依赖运行环境的时区。
 *
 * 一、为什么用 std::map？
 * 序列化顺序只由文件名决定，与插入顺序无关，因此同样的快照必然得到同样的字节和 id。
 * README 特别提醒过：unordered_map 的迭代顺序不确定，会导致同一提交得到不同 id。
 *
 * 二、提交里为什么存“完整快照”而不是 tree 对象？
 * gitlite 是扁平仓库，文件数量有限，README 也只要求提交包含
 * “文件 blob 引用、父引用、日志消息和提交时间”。完整 map 实现最简单，
 * checkout/status 直接查表即可。代价是每个提交都重复存一份“文件名 -> blob id”
 * 的映射（文件内容本身仍然共享 Blob）；以后若想省空间，可以引入 tree 对象，
 * 对外的 getFiles()/serialize() 接口不必大改。
 *
 * 三、提交不记录自己属于哪个分支。
 * 分支、标签、HEAD 都只是指向 commit id 的引用，由仓库（Repository）负责保存。
 * 新提交只会追加新对象、移动引用，不会改动旧对象，因此历史不可变。
 *
 * 序列化格式（body 长度写在头部）：
 *     commit <body 长度>\0
 *     parent <id>\n              （0~2 行，按父提交顺序）
 *     timestamp <秒数>\n
 *     file <blob id> <文件名>\n   （按文件名升序）
 *     message <消息字节数>\n<消息原文>
 *
 * 消息放在最后并用长度标记，因此可以包含换行和任意字节，
 * 序列化结果也不依赖消息是否以换行结尾。
 */
class Commit : public GitObject {
public:
    /// 文件名 -> Blob id；std::map 保证序列化顺序确定。
    using FileSnapshot = std::map<std::string, std::string>;

    /**
     * @param files      提交后的完整文件快照
     * @param parents    父提交 id，按顺序保存（0、1 或 2 个）
     * @param message    提交信息，可以包含换行
     * @param timestamp  提交时间（Unix 秒）
     *
     * 构造时校验不变量，保证能构造出来的 Commit 一定能被序列化并写入对象库：
     *   - 文件名非空、不含 '/'、反斜杠、换行（符合 gitlite 扁平工作目录的约定）；
     *   - 每个 blob id、父提交 id 都是 40 位十六进制；
     *   - 父提交最多 2 个。
     * 不满足时抛 GitliteException。
     *
     * 注意：空提交消息在这一层是允许的；“提交消息不能为空”是 commit 命令的规则，
     * 由命令层负责报 "Please enter a commit message."。
     */
    Commit(FileSnapshot files,
           std::vector<std::string> parents,
           std::string message,
           std::time_t timestamp);

    std::string type() const override { return "commit"; }

    /// 快照本身；以后 status/checkout/merge 比较或写出文件时使用。
    const FileSnapshot& getFiles() const { return files_; }

    /// 父提交列表；log 只走第一个父，global-log/merge 需要全部父。
    const std::vector<std::string>& getParents() const { return parents_; }

    /// 第 index 个父提交（0 或 1）；越界时抛 std::out_of_range。
    const std::string& getParent(std::size_t index) const;

    /// 提交信息与时间：log/show 打印时使用。
    const std::string& getMessage() const { return message_; }
    std::time_t getTimestamp() const { return timestamp_; }

    /// 是否有两个父提交（合并提交）。log 用它决定是否打印 "Merge:" 行。
    bool isMerge() const { return parents_.size() == 2; }

    /**
     * 序列化格式见类注释。body 的字段顺序固定：
     * 先按数组顺序写父提交，再写时间戳，再按文件名升序写快照，最后写消息。
     * 这些顺序都不依赖 map/vector 之外的任何状态，因此结果确定：
     * 同样的父提交、时间、快照、消息，永远得到同样的字节和 id。
     *
     * 例（初始提交）：
     *     body = "timestamp 0\nmessage 14\ninitial commit"   （37 字节）
     *     完整 = "commit 37\0" + body                         （47 字节）
     */
    std::string serialize() const override;

    /**
     * 从序列化字节恢复 Commit。
     *
     * 解析过程会检查：类型头、时间戳是否重复、父提交/blob id 是否合法、
     * 文件名是否重复、消息长度是否恰好用尽剩余字节、必需字段是否齐全。
     * 结构不合法时抛 GitliteException。
     */
    static Commit deserialize(const std::string& data);

private:
    FileSnapshot files_;
    std::vector<std::string> parents_;
    std::string message_;
    std::time_t timestamp_;
};

#endif // COMMIT_H
