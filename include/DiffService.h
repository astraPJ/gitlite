#ifndef DIFF_SERVICE_H
#define DIFF_SERVICE_H

#include <string>

#include "Commit.h"

class Repository;
class WorkingTree;

/**
 * DiffService：README Bonus-2 规定的“按行比较 + unified diff 文本”。
 *
 * 一、三种比较范围
 *   - 两个提交快照：比较两个快照文件名并集里的路径；
 *   - 提交与工作目录：只遍历该提交跟踪的文件（未跟踪的新文件不参与比较），
 *     提交跟踪而工作目录已删除的文件输出为删除；
 *   - 暂存区完全忽略：diff 只看提交内容与工作目录内容。
 *
 * 二、单文件输出格式
 *
 *     diff --gitlite a/<name> b/<name>
 *     --- a/<name>          （新增文件为 /dev/null）
 *     +++ b/<name>          （删除文件为 /dev/null）
 *     @@ -旧起始,旧行数 +新起始,新行数 @@
 *      <上下文行>           每条变更保留前后各 3 行
 *     -<旧行>
 *     +<新行>
 *
 *   - 相邻变更之间不超过 6 个未修改行时合并为同一个 hunk；
 *   - 某一侧行数确实为 0 时该侧起始行写 0（整文件新增/删除、空文件转换）；
 *   - 行内容按原始字节比较，只有字节 '\n' 是行结束符（CRLF 与 LF 不同，
 *     输出时保留原始 '\r'）；某行不以 '\n' 结尾时，在该行之后额外输出
 *     一行 `\ No newline at end of file`；
 *   - 新增/删除空文件只输出三行文件头，不输出 hunk。
 *
 * 三、编辑序列
 * 按“完整行”比较的 LCS 生成。当删除旧行与添加新行能得到相同长度的 LCS 时，
 * 优先删除旧行（dp[i+1][j] >= dp[i][j+1] 时删除），从而保证输出唯一。
 *
 * 四、职责边界
 * 只读仓库、不打印、不修改任何状态；两个内容相同的文件返回空串，
 * 因此 SomeObj 可以直接把结果写到 stdout。
 */
class DiffService {
public:
    /// 两个提交快照之间的差异（文件名并集，按名字典序输出）。
    static std::string diffSnapshots(const Repository& repository,
                                     const Commit::FileSnapshot& oldFiles,
                                     const Commit::FileSnapshot& newFiles);

    /// 一个提交快照与工作目录之间的差异（只遍历 oldFiles 中的文件）。
    static std::string diffAgainstWorkingTree(const Repository& repository,
                                              const Commit::FileSnapshot& oldFiles,
                                              const WorkingTree& tree);

    /**
     * 单个文件的差异（含文件头）。
     * oldExists / newExists 决定该侧写 a/<name> 还是 /dev/null；
     * 两侧都存在且内容完全相同时返回空串。
     */
    static std::string diffFile(const std::string& filename,
                                bool oldExists, const std::string& oldContents,
                                bool newExists, const std::string& newContents);
};

#endif // DIFF_SERVICE_H
