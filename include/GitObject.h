#ifndef GIT_OBJECT_H
#define GIT_OBJECT_H

#include <cstddef>
#include <string>

/**
 * GitObject：对象库中所有不可变对象的公共基类。
 *
 * 一、为什么需要这一层？
 * Blob 和 Commit 都需要“40 位十六进制 id、类型头、长度校验、序列化/反序列化”
 * 这些共性。抽到基类以后：
 *   - ObjectStore::write(const GitObject&) 可以统一接收 Blob 或 Commit，
 *     不必为两种对象各写一份写入逻辑；
 *   - id 的计算、对象头格式、id 合法性判断只有一份实现，不会两边不一致。
 *
 * 二、对象在内存/磁盘里长什么样？
 *     "<type> <body 字节数>\0<body>"
 * 其中 \0 是真正的 NUL 字节（不是两个字符），body 长度按字节数计算。例如：
 *
 *     Blob("This is a wug.\n")
 *         -> b"blob 15\x00This is a wug.\n"
 *
 *     初始提交（空快照、无父、时间 0、消息 "initial commit"）
 *         -> b"commit 37\x00timestamp 0\nmessage 14\ninitial commit"
 *
 * 三、id 是什么？
 * id = SHA-1(整个序列化字节串)，40 位小写十六进制。因为 id 只由内容决定：
 *   - 同样的文件内容在对象库中只会保存一份（去重）；
 *   - 同样的提交信息在任何仓库都会得到同一个 id（初始提交在所有仓库相同）；
 *   - 已写入的对象无法在不改变 id 的情况下被修改（历史不可变）。
 *
 * 四、约定
 * 子类构造完成后不得再修改内部数据；getId() 的结果会被缓存，改了内容缓存就不对了。
 * 这一层不打印任何东西、不调用 exit：出错统一抛 GitliteException，
 * “按规范打印哪句错误”留给以后的命令层决定。
 */
class GitObject {
public:
    /// 对象 id 的固定长度：40 位十六进制字符。
    static const std::size_t ID_LENGTH = 40;

    /// 基类必须有虚析构：以后可能通过 GitObject* 持有并销毁子类对象。
    virtual ~GitObject();

    /// 对象类型名："blob" 或 "commit"；序列化头的前缀就由它决定。
    virtual std::string type() const = 0;

    /**
     * 完整的序列化字节串：对象头 + body。
     * 子类必须保证同样的字段永远生成同样的字节（确定性），
     * 否则同一个对象会得到不同的 id，对象库的去重和不可变性都会失效。
     */
    virtual std::string serialize() const = 0;

    /**
     * 对象 id（SHA-1(serialize())），第一次调用时计算，之后返回缓存。
     * 返回 const 引用，避免每次调用都复制 40 个字符。
     */
    const std::string& getId() const;

    /**
     * 是否为合法的 40 位十六进制对象 id。
     * 用途：校验用户输入的 revision/id、校验 Commit 中记录的父提交和 blob id、
     * 过滤对象目录里的文件名（排除 .tmp 等临时文件）。
     * 注意：这里接受大写 A-F，但程序生成和落盘的 id 一律是小写。
     */
    static bool isValidId(const std::string& id);

protected:
    /**
     * 生成对象头 "<type> <bodySize>\0"。
     * 注意 NUL 必须作为真正的字节写进 std::string，
     * 因此用 std::string(1, '\0')，不能直接写 "\0"（会被 C 字符串规则截断）。
     */
    std::string makeHeader(std::size_t bodySize) const;

    /**
     * 解析并校验 DATA 的对象头，返回 body 的起始下标。
     *
     * 依次检查：
     *   1. 前缀是否为 expectedType + " "（防止把 Blob 当 Commit 解析）；
     *   2. 长度是否为十进制数字，并做溢出检查；
     *   3. 数字后面是否紧跟真正的 '\0'；
     *   4. 声明的 body 长度是否恰好等于实际剩余字节数。
     *
     * 任何一步不满足都抛 GitliteException。Blob/Commit 的 deserialize 都复用它，
     * 保证格式校验只有一份实现。
     */
    static std::size_t parseHeader(const std::string& data,
                                   const std::string& expectedType);

private:
    /// id 缓存。mutable 是因为 getId() 是 const，但第一次调用需要写入缓存；
    /// 对象一旦构造完成就不再变化，所以缓存永远有效。
    mutable std::string id_;
};

#endif // GIT_OBJECT_H
