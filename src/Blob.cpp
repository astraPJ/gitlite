#include "../include/Blob.h"

/**
 * Blob 的实现：只做“原始字节 <-> 序列化字节”的转换。
 *
 * 序列化例子：
 *     Blob("This is a wug.\n")
 *         -> b"blob 15\x00This is a wug.\n"
 * 其中 15 是内容字节数，\x00 是对象头与 body 之间的 NUL。
 */

// 直接拷贝原始字节。文件可能很大，这里暂不做移动优化，保持接口简单。
Blob::Blob(const std::string& contents) : contents_(contents) {}

std::string Blob::serialize() const {
    // 头部 + 原始内容；makeHeader 负责拼出 "blob <size>\0"。
    // 不追加换行、不做编码转换，保证内容逐字节保真。
    return makeHeader(contents_.size()) + contents_;
}

Blob Blob::deserialize(const std::string& data) {
    // parseHeader 会校验类型、长度格式和实际长度；返回 body 起点后原样取出内容。
    const std::size_t bodyOffset = parseHeader(data, "blob");
    return Blob(data.substr(bodyOffset));
}
