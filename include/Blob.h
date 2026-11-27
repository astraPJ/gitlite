#ifndef BLOB_H
#define BLOB_H

#include <cstddef>
#include <string>

#include "GitObject.h"

/**
 * Blob：文件内容的不可变实体。
 *
 * Blob 只保存工作文件在某一时刻的原始字节，不保存文件名，也不知道自己来自
 * 哪个提交。文件名属于 Commit 中的快照（Commit::FileSnapshot），因此：
 *   - 两个不同文件、不同提交只要内容相同，就共享同一个 Blob；
 *   - 对象库中只会保存一份，id 也相同。
 *
 * 内容允许任意二进制：NUL、0xFF、CRLF 都可以，因为 std::string 带长度，
 * 读写时也始终使用 size()，不依赖 C 字符串的 '\0' 结尾。
 *
 * 序列化格式（与真实 git 的 loose blob 一致）：
 *     "blob <内容字节数>\0<原始内容>"
 * 例如：
 *     Blob("This is a wug.\n")
 *         -> b"blob 15\x00This is a wug.\n"
 *
 * 注意：serialize() 不会给内容补换行、也不会把 CRLF 转成 LF。
 * 文件内容必须逐字节保真，否则 checkout 回来的文件和原文件不一致，
 * add 的“与当前提交相同就清空暂存区”判断也会出错。
 */
class Blob : public GitObject {
public:
    /**
     * 用文件的原始内容构造。
     * 默认参数表示空文件：空文件是合法的，空 Blob 的 id 是
     * e69de29bb2d1d6434b8b29ae775ad8c2e48c5391。
     */
    explicit Blob(const std::string& contents = "");

    std::string type() const override { return "blob"; }

    /// 只读的内容访问；以后 checkout 写回文件、status/diff 比较内容都会用到。
    const std::string& getContents() const { return contents_; }

    /// 内容的字节数（不是字符数）；序列化头里的长度就是它。
    std::size_t size() const { return contents_.size(); }

    /// 序列化为 "blob <字节数>\0<内容>"，内容逐字节原样保存。
    std::string serialize() const override;

    /**
     * 从序列化字节恢复 Blob。
     * 类型不是 blob、长度声明与实际不符、被截断时抛 GitliteException，
     * 不会返回“半截内容”。
     */
    static Blob deserialize(const std::string& data);

private:
    /// 文件的原始字节，逐字节保存。
    std::string contents_;
};

#endif // BLOB_H
