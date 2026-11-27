#include "../include/IgnoreRules.h"

#include "../include/Utils.h"

IgnoreRules IgnoreRules::loadFromFile(const std::string& path) {
    IgnoreRules rules;
    if (!Utils::isFile(path)) {
        // 没有 .gitliteignore 时，等价于“没有任何规则”。
        return rules;
    }
    rules.parse(Utils::readContentsAsString(path));
    return rules;
}

void IgnoreRules::parse(const std::string& contents) {
    std::size_t pos = 0;
    while (pos < contents.size()) {
        const std::size_t endOfLine = contents.find('\n', pos);
        std::string line = (endOfLine == std::string::npos)
                               ? contents.substr(pos)
                               : contents.substr(pos, endOfLine - pos);
        pos = (endOfLine == std::string::npos) ? contents.size() : endOfLine + 1;

        // 只去掉 Windows 行尾的 \r；行内和行末的空格都属于模式本身。
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty() || line[0] == '#') {
            continue;
        }

        Rule rule;
        rule.negated = false;
        std::size_t i = 0;
        if (line[0] == '!') {
            rule.negated = true;
            ++i;
        }
        // 行首（可选 '!' 之后）的 '/' 表示从根目录匹配；扁平仓库里等价于去掉它。
        if (i < line.size() && line[i] == '/') {
            ++i;
        }

        while (i < line.size()) {
            const char ch = line[i];
            if (ch == '\\') {
                // 反斜杠转义下一个字符；行末孤立的 '\' 按普通字符处理。
                if (i + 1 < line.size()) {
                    rule.tokens.push_back(Token{Token::LITERAL, line[i + 1]});
                    i += 2;
                } else {
                    rule.tokens.push_back(Token{Token::LITERAL, '\\'});
                    ++i;
                }
            } else if (ch == '*') {
                rule.tokens.push_back(Token{Token::STAR, '\0'});
                ++i;
            } else if (ch == '?') {
                rule.tokens.push_back(Token{Token::QUESTION, '\0'});
                ++i;
            } else {
                rule.tokens.push_back(Token{Token::LITERAL, ch});
                ++i;
            }
        }
        rules_.push_back(rule);
    }
}

bool IgnoreRules::matches(const Rule& rule, const std::string& filename) {
    // 经典通配符匹配：'*' 可以吞任意长度，用最近一个 '*' 的位置回溯。
    std::size_t tokenIndex = 0;
    std::size_t nameIndex = 0;
    std::size_t lastStarToken = std::string::npos;
    std::size_t lastStarName = 0;

    while (nameIndex < filename.size()) {
        if (tokenIndex < rule.tokens.size()
                && rule.tokens[tokenIndex].kind != Token::STAR
                && (rule.tokens[tokenIndex].kind == Token::QUESTION
                    || rule.tokens[tokenIndex].literal == filename[nameIndex])) {
            ++tokenIndex;
            ++nameIndex;
        } else if (tokenIndex < rule.tokens.size()
                   && rule.tokens[tokenIndex].kind == Token::STAR) {
            lastStarToken = tokenIndex;
            lastStarName = nameIndex;
            ++tokenIndex;
        } else if (lastStarToken != std::string::npos) {
            // 回溯：让最近的那个 '*' 多吞一个字符。
            tokenIndex = lastStarToken + 1;
            ++lastStarName;
            nameIndex = lastStarName;
        } else {
            return false;
        }
    }

    // 名字结束后，模式里只剩下 '*' 才算完全匹配。
    while (tokenIndex < rule.tokens.size()
           && rule.tokens[tokenIndex].kind == Token::STAR) {
        ++tokenIndex;
    }
    return tokenIndex == rule.tokens.size();
}

bool IgnoreRules::isIgnored(const std::string& filename) const {
    bool ignored = false;
    // 规则按文件中的顺序保存；最后一条匹配的规则决定结果。
    for (const Rule& rule : rules_) {
        if (matches(rule, filename)) {
            ignored = !rule.negated;
        }
    }
    return ignored;
}
