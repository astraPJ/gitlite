#ifndef MERGE_SERVICE_H
#define MERGE_SERVICE_H

#include <string>
#include <vector>

#include "Commit.h"

class Repository;
class WorkingTree;

/**
 * MergeService：merge 命令的算法核心（找分割点、三路比较、生成冲突内容）。
 *
 * 一、为什么单独抽出来？
 * merge 的规则集中在 README 的 8 条文件规则里，命令层只应该负责：
 * 按顺序检查失败情况、调用算法、创建提交、打印消息。把三路比较放进
 * MergeService 可以让 SomeObj::merge 保持很短，也让“只读规划”和
 * “真正写工作目录”分成两步：
 *
 *   findSplitPoint()  → planMerge()（只读）→ hasUntrackedFileInTheWay()
 *   → apply()（写工作文件与冲突 Blob）→ 命令层创建合并提交
 *
 * 这样未跟踪文件检查一定发生在任何修改之前，失败时工作目录不会被动过。
 *
 * 二、三路比较的输入
 *   - base   ：分割点提交；
 *   - current：当前分支头（第一父）；
 *   - given  ：被合并分支头（第二父）。
 * 每个路径根据“相对 base 是否被修改”分成四类，与 README 的 8 条规则一一对应：
 *   - 只有给定分支修改 → 采用给定版本（存在则写+暂存，删除则删）；
 *   - 只有当前分支修改 → 保持当前（工作目录也不动）；
 *   - 两边以相同方式修改 → 保持当前（工作目录不动）；
 *   - 两边以不同方式修改 → 冲突，整体写成三行冲突标记并暂存。
 *
 * 三、它不负责什么
 * 不打印、不调用 exit、不检查暂存区/分支名/自身合并、不移动引用。
 * 失败消息与“You have uncommitted changes.”等检查都在 SomeObj 中完成。
 */
class MergeService {
public:
    /**
     * 一次普通合并的只读方案：
     *   - result   ：合并后的完整快照（冲突路径先保留当前版本，apply 时再替换）；
     *   - writes   ：需要写入给定版本的工作文件路径；
     *   - deletes  ：需要从工作目录删除的路径；
     *   - conflicts：需要写入冲突标记的路径。
     * 三个列表互不重叠，且它们的并集就是“本次 merge 实际会改动的工作路径”。
     */
    struct Plan {
        Commit::FileSnapshot result;
        std::vector<std::string> writes;
        std::vector<std::string> deletes;
        std::vector<std::string> conflicts;
    };

    MergeService(Repository& repository, const WorkingTree& tree);

    /**
     * 按 README 的确定性规则求分割点：
     *   1. 收集当前分支头的全部祖先（含自身，沿所有父提交）；
     *   2. 从给定分支头开始 BFS（含自身，父提交按存储顺序入队）；
     *   3. 第一个属于当前祖先集合的提交就是分割点。
     * 返回提交 id；两个分支必有公共祖先（初始提交），查不到视为仓库损坏。
     */
    std::string findSplitPoint(const Commit& current,
                               const Commit& given) const;

    /// 只读地计算普通合并方案（不写文件、不写对象）。
    Plan planMerge(const Commit& base, const Commit& current,
                   const Commit& given) const;

    /**
     * 未跟踪文件检查：只看本次合并实际会写入/覆盖的路径（writes + conflicts）。
     * 删除路径必然被当前提交跟踪，不可能出现未跟踪文件。
     */
    bool hasUntrackedFileInTheWay(const Commit& current,
                                  const Plan& plan) const;

    /**
     * 应用方案：写 workdir 的给定版本、删除该删的文件、生成冲突 Blob 并写入
     * 工作目录，返回最终快照（供命令层创建合并提交）。
     * 调用前必须已通过 hasUntrackedFileInTheWay()。
     */
    Commit::FileSnapshot apply(const Commit& current, const Commit& given,
                               const Plan& plan) const;

private:
    /// 读取快照中某路径的 Blob 内容；路径不在快照中时返回空串（视为已删除）。
    std::string readSnapshotFile(const Commit::FileSnapshot& files,
                                 const std::string& path) const;

    Repository& repository_;
    const WorkingTree& tree_;
};

#endif // MERGE_SERVICE_H
