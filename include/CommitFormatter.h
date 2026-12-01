#ifndef COMMIT_FORMATTER_H
#define COMMIT_FORMATTER_H

#include <ctime>
#include <string>

#include "Commit.h"

/**
 * CommitFormatter：把 Commit 渲染成 log / global-log 规定的文本格式。
 *
 * 单条格式固定为：
 *
 *     ===
 *     commit <完整 40 位 id>
 *     Merge: <父1前7位> <父2前7位>      （仅合并提交才有这一行）
 *     Date: Sun Nov 09 20:00:05 2025 +0800
 *     <提交消息>
 *     （空行）
 *
 * 设计上把“格式”从“遍历”里拆出来：
 *   - log / global-log 只负责决定输出哪些提交、按什么顺序；
 *   - CommitFormatter 只负责“一个提交长什么样”；
 *   - 以后的 show 命令也可以复用同一条提交格式。
 */
class CommitFormatter {
public:
    /// 一条提交的完整文本，以 "===" 开头，以空行结尾。
    static std::string formatEntry(const Commit& commit);

    /**
     * 生成 Date 行中 "Date: " 之后的部分，例如：
     *     Sun Nov 09 20:00:05 2025 +0800
     *
     * 时间按程序运行时的本地时区显示（与 README 一致，而不是固定 UTC）。
     * 星期/月份使用固定英文缩写、时区偏移用 ±HHMM 手工计算，
     * 避免依赖 locale 或 std::strftime("%z") 在不同平台上的差异。
     */
    static std::string formatTimestamp(std::time_t timestamp);
};

#endif // COMMIT_FORMATTER_H
