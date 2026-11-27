#ifndef IGNORE_RULES_H
#define IGNORE_RULES_H

#include <cstddef>
#include <string>
#include <vector>

/**
 * IgnoreRules：.gitliteignore 的解析与匹配（gitlite 只处理根目录扁平文件）。
 *
 * 支持的语法（与 README 一致）：
 *   - 每行一条规则，空行无效果；
 *   - 行首 '#' 为注释，匹配以 '#' 开头的文件名要写 \#name；
 *   - '*' 匹配任意长度（含 0）的字符序列，'?' 匹配任意单个字符；
 *   - '\' 转义紧随其后的字符，例如 file\*.txt 里的 '*' 按普通字符匹配；
 *   - 行首 '!' 表示反选，匹配以 '!' 开头的文件名要写 \!name；
 *   - 行首 '/' 表示从根目录匹配；由于只处理根目录文件，foo 与 /foo 等价；
 *   - 多条规则匹配同一文件时，以最后一条匹配规则为准；
 *   - 除行末可能存在的 '\r' 外不裁剪空格。
 *
 * 本类只负责“某个文件名是否被忽略”，不关心文件是否存在、是否被跟踪。
 * add/status/checkout/merge 等命令根据自己的规则决定如何使用 isIgnored()。
 */
class IgnoreRules {
public:
    /// 从 path 读取规则；文件不存在时返回空规则集（不报错）。
    static IgnoreRules loadFromFile(const std::string& path);

    /// 按规则顺序判断文件名是否被忽略（最后一条匹配的规则生效）。
    bool isIgnored(const std::string& filename) const;

private:
    struct Token {
        enum Kind {
            LITERAL,   ///< 一个普通字符
            STAR,      ///< '*'，匹配任意长度
            QUESTION   ///< '?'，匹配单个字符
        };
        Kind kind;
        char literal;  // 仅 LITERAL 有效
    };

    struct Rule {
        bool negated;  // 行首 '!'，匹配后把状态改为“不忽略”
        std::vector<Token> tokens;
    };

    void parse(const std::string& contents);
    static bool matches(const Rule& rule, const std::string& filename);

    std::vector<Rule> rules_;
};

#endif // IGNORE_RULES_H
