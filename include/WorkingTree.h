#ifndef WORKING_TREE_H
#define WORKING_TREE_H

#include <string>
#include <vector>

/**
 * WorkingTree：当前工作目录（仓库根目录）的文件视图。
 *
 * 一、为什么单独抽出来？
 * 命令层需要判断“工作文件存在吗、内容变了吗、哪些文件是未跟踪的”，
 * 这些都建立在“根目录下有哪些普通文件”这一层之上。把这层封装起来：
 *   - status 只关心“某路径的工作文件状态”，不必重复写 opendir/stat；
 *   - checkout / reset / merge 以后要写回或删除工作文件，同一层还能继续扩展；
 *   - 目录枚举显式用 Utils::isFile 判断（不依赖某些文件系统会返回
 *     DT_UNKNOWN 的 dirent.d_type），避免漏掉真实文件。
 *
 * 二、范围
 * gitlite 只处理根目录的普通文件，不递归子目录；.gitlite 是目录，
 * 因此天然不会被枚举为工作文件。
 *
 * 三、职责边界
 * 本类只操作工作目录、不打印、不修改仓库状态（refs/index）；是否忽略某个文件、
 * 是否被暂存、某次切换要写哪些文件等语义判断仍由命令层 / IgnoreRules /
 * StagingArea / CheckoutService 决定。status 只调用只读接口，
 * checkout / reset 才会用到 writeFile / removeFile。
 */
class WorkingTree {
public:
    /**
     * 根目录下所有普通文件名（不含子目录），按字典序升序。
     * 目录本身（包括 .gitlite）和特殊文件不会被列出。
     */
    std::vector<std::string> listFiles() const;

    /// 该路径是否是根目录下的普通文件。
    bool isFile(const std::string& filename) const;

    /// 读取文件的原始字节（不解码、不转换换行）。调用方需保证文件存在。
    std::string readFile(const std::string& filename) const;

    /**
     * 用 CONTENTS 创建或覆盖工作文件（二进制安全，不补换行）。
     * checkout/reset 把提交里的 Blob 内容写回工作目录时使用。
     */
    void writeFile(const std::string& filename, const std::string& contents) const;

    /**
     * 删除工作文件；文件本来就不存在时什么也不做。
     * 只删除普通文件，不会误删目录（例如 .gitlite）。
     */
    void removeFile(const std::string& filename) const;

    /**
     * 工作文件当前内容对应的 Blob id，用于和提交 / 暂存区的 blob id 比较。
     * 只计算哈希，不写入对象库，因此 status 是只读命令。
     * 文件不存在时 Utils 读取会抛异常，调用方应先 isFile() 判断。
     */
    std::string blobIdOf(const std::string& filename) const;
};

#endif // WORKING_TREE_H
