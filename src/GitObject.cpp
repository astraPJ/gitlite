#include "../include/GitObject.h"

#include <cctype>
#include <limits>

#include "../include/GitliteException.h"
#include "../include/Utils.h"

/**
 * GitObject 的实现。
 *
 * 这里只放所有对象共用的逻辑：
 *   - id 的懒计算与缓存（依赖 Utils::sha1）；
 *   - 对象头的生成与解析；
 *   - 40 位十六进制 id 的合法性判断。
 * 具体类型（Blob/Commit）只负责自己的 body 怎么拼、怎么拆。
 */

// 静态常量在类内已有初值，这里提供定义（C++14 中 odr-use 时需要）。
const std::size_t GitObject::ID_LENGTH;

// 虚析构：目前没有通过基类指针 delete 的场景，但基类有虚函数就应遵循这个规则。
GitObject::~GitObject() = default;

const std::string& GitObject::getId() const {
    // 懒计算：构造对象时不哈希，只有真正需要 id 时才计算一次，之后直接命中缓存。
    // 注意：ObjectStore::write 为了确保“文件名 == 实际落盘字节的 SHA-1”，
    // 会对即将写入的 data 直接调用 Utils::sha1(data)，得到的结果与这里相同。
    if (id_.empty()) {
        id_ = Utils::sha1(serialize());
    }
    return id_;
}

std::string GitObject::makeHeader(std::size_t bodySize) const {
    // 头部格式："<type> <bodySize>\0"。
    // std::string(1, '\0') 保证 NUL 被真正写进字符串，而不是被 C 字符串截断。
    return type() + " " + std::to_string(bodySize) + std::string(1, '\0');
}

bool GitObject::isValidId(const std::string& id) {
    if (id.size() != ID_LENGTH) {
        return false;
    }
    for (char ch : id) {
        // 先转成 unsigned char 再传给 isxdigit，避免负值 char 触发未定义行为。
        if (!std::isxdigit(static_cast<unsigned char>(ch))) {
            return false;
        }
    }
    return true;
}

std::size_t GitObject::parseHeader(const std::string& data,
                                   const std::string& expectedType) {
    // 1. 类型前缀必须匹配，例如 "blob " / "commit "。
    const std::string prefix = expectedType + " ";
    if (data.compare(0, prefix.size(), prefix) != 0) {
        throw GitliteException("corrupt object: expected " + expectedType);
    }

    // 2. 逐位解析十进制长度，并防止 size_t 溢出。
    std::size_t pos = prefix.size();
    std::size_t bodySize = 0;
    bool hasDigit = false;
    while (pos < data.size() && data[pos] >= '0' && data[pos] <= '9') {
        const std::size_t digit = static_cast<std::size_t>(data[pos] - '0');
        if (bodySize > (std::numeric_limits<std::size_t>::max() - digit) / 10) {
            throw GitliteException("corrupt object: body too large");
        }
        bodySize = bodySize * 10 + digit;
        hasDigit = true;
        ++pos;
    }

    // 3. 至少有一位数字，且数字后面必须是真正的 NUL。
    if (!hasDigit || pos >= data.size() || data[pos] != '\0') {
        throw GitliteException("corrupt object: malformed header");
    }
    ++pos;

    // 4. body 长度必须和声明完全一致，截断或多出字节都视为损坏。
    if (data.size() - pos != bodySize) {
        throw GitliteException("corrupt object: body length mismatch");
    }
    return pos;
}
