#ifndef STATUS_REPORT_H
#define STATUS_REPORT_H

#include <string>
#include <vector>

class Repository;
class WorkingTree;

/**
 * StatusReport：一次 `gitlite status` 的完整结果。
 *
 * 之所以把“计算”和“输出”放在同一个类里：
 *   - status 的五个小节各自都有排序、去重、分类规则，命令层不应该再关心；
 *   - 计算过程只读 Repository / WorkingTree，不打印、不改状态；
 *   - render() 负责唯一的输出格式，格式改动只影响这一处。
 *
 * 五个小节（顺序固定，永远是下面这样，空小节只保留标题）：
 *   1. Branches                         当前分支名前加 '*'
 *   2. Staged Files                     暂存待添加
 *   3. Removed Files                    暂存待删除
 *   4. Modifications Not Staged For Commit   带 " (modified)" / " (deleted)"
 *   5. Untracked Files                  未跟踪的普通文件
 * 小节之间恰好一个空行，最后一个小节后不再输出额外空行。
 *
 * 一、Modifications 的判定基准
 * 每个路径只出现一次；先决定“拿工作文件和谁比”：
 *   - 已暂存待添加：与暂存区里的 Blob 比（add 之后又被改 / 被删）；
 *   - 当前提交跟踪、且没有暂存删除：与当前提交里的 Blob 比；
 *   - 已暂存待删除：不进入本节（工作文件若被重新创建，算未跟踪文件）。
 * 文件存在但内容不同 → (modified)；文件不存在 → (deleted)。
 *
 * 二、Untracked 的判定
 * 工作目录中所有普通文件里，排除“已暂存待添加”和“被当前提交正常跟踪”的路径；
 * 被 .gitliteignore 忽略的也不显示。唯一的例外是“当前提交跟踪 → 暂存删除 →
 * 又被重新创建”的同名文件：README 明确要求它出现在 Untracked Files 中，
 * 即使名字匹配 ignore 规则也不能隐藏。
 */
class StatusReport {
public:
    /// 未暂存修改的两种状态。
    enum ModificationKind {
        MODIFIED,  ///< 工作文件存在，但内容与比较基准不同
        DELETED    ///< 比较基准里有这个路径，但工作文件不存在
    };

    struct Modification {
        std::string filename;
        ModificationKind kind;
    };

    /**
     * 读取仓库状态与工作目录，生成完整报告。
     * 只读：不写对象、不改 refs/index、不动工作文件。
     */
    static StatusReport build(const Repository& repository,
                              const WorkingTree& tree);

    /// 生成 README 规定的完整 status 文本（末尾不带额外空行）。
    std::string render() const;

private:
    std::vector<std::string> branches_;         ///< 含远程跟踪分支，按名字典序
    std::string currentBranch_;                 ///< 当前分支名，用于加 '*'
    std::vector<std::string> stagedFiles_;      ///< 暂存待添加，按名字典序
    std::vector<std::string> removedFiles_;     ///< 暂存待删除，按名字典序
    std::vector<Modification> modifications_;   ///< 按文件名排序
    std::vector<std::string> untrackedFiles_;   ///< 按名字典序
};

#endif // STATUS_REPORT_H
