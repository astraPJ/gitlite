#ifndef CHECKOUT_SERVICE_H
#define CHECKOUT_SERVICE_H

#include <string>

#include "Commit.h"

class Repository;
class WorkingTree;

/**
 * CheckoutService：把工作目录切换到某个提交快照，以及单文件检出。
 *
 * 一、为什么单独抽出来？
 * `checkout [branch]` 和 `reset [revision]` 的核心步骤完全一样：
 *   1. 判断目标快照里有没有“会挡住切换”的未跟踪文件；
 *   2. 写入目标提交跟踪的文件，删除“当前提交跟踪但目标不跟踪”的文件；
 *   3. 清空暂存区（由命令层做，因为两者对 HEAD/分支的处理不同）。
 * 把这段逻辑集中在这里，reset 就能真正复用 checkout 的代码（README 的提示），
 * 也保证两条命令的未跟踪检查、ignore 规则、删除范围永远一致。
 *
 * 二、它不负责什么
 *   - 不打印、不调用 exit：失败情况由命令层翻译成规范错误消息；
 *   - 不解析 revision、不检查分支是否存在、不移动 HEAD 或分支头；
 *   - 不清空暂存区（命令层在成功后统一做）。
 *
 * 三、未跟踪文件检查的精确定义
 * 目标快照中的路径 p 满足以下全部条件时，视为“未跟踪文件挡路”：
 *   - 当前提交不跟踪 p；
 *   - p 没有被暂存待添加；
 *   - 工作目录里确实有同名的普通文件；
 *   - p 没有被当前 .gitliteignore 忽略。
 * 被忽略的未跟踪文件允许被目标版本直接覆盖（README 明确允许）。
 *
 * 四、切换快照的写入范围
 *   - 目标提交跟踪的每个文件都用目标版本写入（README 要求“用目标版本覆盖”）；
 *   - 当前提交跟踪、但目标提交不跟踪的文件被删除；
 *   - 与本次切换无关的工作文件（未跟踪、被忽略、仅暂存）一律不动。
 */
class CheckoutService {
public:
    CheckoutService(const Repository& repository, const WorkingTree& tree);

    /**
     * 目标快照中是否有会被覆盖的未跟踪工作文件。
     * 只读检查：不写文件、不改 index/refs，因此失败时可以安全地直接报错退出。
     */
    bool hasUntrackedFileInTheWay(const Commit& current,
                                  const Commit& target) const;

    /**
     * 把工作目录同步到 target 快照：
     * 写入 target 跟踪的文件，删除 current 跟踪但 target 不跟踪的文件。
     * 调用前必须先通过 hasUntrackedFileInTheWay() 检查。
     */
    void switchToSnapshot(const Commit& current, const Commit& target) const;

    /**
     * 用 commit 中的版本覆盖单个工作文件。
     * 该提交不跟踪 filename 时返回 false（由命令层报
     * "File does not exist in that commit."），不修改工作目录。
     */
    bool checkoutFile(const Commit& commit, const std::string& filename) const;

private:
    const Repository& repository_;
    const WorkingTree& tree_;
};

#endif // CHECKOUT_SERVICE_H
