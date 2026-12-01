#include "../include/WorkingTree.h"

#include <algorithm>
#include <dirent.h>

#include "../include/Blob.h"
#include "../include/Utils.h"

std::vector<std::string> WorkingTree::listFiles() const {
    std::vector<std::string> names;
    DIR* dir = opendir(".");
    if (dir == nullptr) {
        return names;
    }

    struct dirent* entry = nullptr;
    while ((entry = readdir(dir)) != nullptr) {
        const std::string name(entry->d_name);
        if (name == "." || name == "..") {
            continue;
        }
        // 不信任 d_type（部分文件系统返回 DT_UNKNOWN），统一用 stat 判断。
        // 目录（例如 .gitlite）因此不会被当成工作文件。
        if (Utils::isFile(name)) {
            names.push_back(name);
        }
    }
    closedir(dir);

    std::sort(names.begin(), names.end());
    return names;
}

bool WorkingTree::isFile(const std::string& filename) const {
    // 工作目录里的相对路径：当前目录就是仓库根目录。
    return Utils::isFile(filename);
}

std::string WorkingTree::readFile(const std::string& filename) const {
    return Utils::readContentsAsString(filename);
}

void WorkingTree::writeFile(const std::string& filename,
                            const std::string& contents) const {
    // 二进制安全地创建/覆盖；父目录最多就是工作目录根，不存在的情况也兼容。
    Utils::writeContents(filename, contents);
}

void WorkingTree::removeFile(const std::string& filename) const {
    // restrictedDelete 是课程工具：只删除普通文件，并确认当前目录确实是
    // 一个已初始化的 gitlite 工作目录，避免误删仓库外的文件。
    if (Utils::isFile(filename)) {
        Utils::restrictedDelete(filename);
    }
}

std::string WorkingTree::blobIdOf(const std::string& filename) const {
    // Blob 的 id 只由字节内容决定，因此只需在内存里构造并哈希，
    // 不必写入 .gitlite/objects —— status 不产生任何仓库副作用。
    return Blob(readFile(filename)).getId();
}
