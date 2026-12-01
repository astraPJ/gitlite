#include "../include/ObjectStore.h"

#include <algorithm>
#include <cstdio>
#include <dirent.h>

#include "../include/GitliteException.h"
#include "../include/Utils.h"

/**
 * ObjectStore 的实现：把 GitObject 序列化后以 id 为文件名写入
 * .gitlite/objects，并在读取时校验内容与 id 是否一致。
 *
 * 这里用到的现成工具（都在 Utils 中，不需要自己实现系统调用）：
 *   - Utils::sha1            计算对象 id；
 *   - Utils::readContentsAsString / writeContents  二进制安全的整文件读写；
 *   - Utils::createDirectories                     递归创建对象目录；
 *   - Utils::join / isFile                         路径拼接与存在性检查。
 */

namespace {

/// 判断 text 是否以 prefix 开头；用来检查对象头的 "blob " / "commit " 前缀。
bool startsWith(const std::string& text, const std::string& prefix) {
    return text.size() >= prefix.size()
        && text.compare(0, prefix.size(), prefix) == 0;
}

/**
 * 列出目录下的普通文件，按名字排序。
 *
 * 这里显式用 Utils::isFile 判断而不依赖 dirent 的 d_type：
 * 某些文件系统（以及部分平台）返回的 d_type 是 DT_UNKNOWN，
 * 如果只认 DT_REG 会漏掉真实文件。
 */
std::vector<std::string> listFiles(const std::string& directory) {
    std::vector<std::string> names;
    DIR* dir = opendir(directory.c_str());
    if (dir == nullptr) {
        // 目录还不存在（例如仓库刚 init、还没写过对象）时返回空列表。
        return names;
    }
    struct dirent* entry = nullptr;
    while ((entry = readdir(dir)) != nullptr) {
        const std::string name(entry->d_name);
        if (name == "." || name == "..") {
            continue;
        }
        if (Utils::isFile(Utils::join(directory, name))) {
            names.push_back(name);
        }
    }
    closedir(dir);
    std::sort(names.begin(), names.end());
    return names;
}

} // namespace

ObjectStore::ObjectStore(const std::string& directory)
    : directory_(directory) {}

std::string ObjectStore::write(const GitObject& object) {
    // 1. 取对象的确定性序列化字节；id 就是这些字节的 SHA-1。
    const std::string data = object.serialize();
    const std::string id = Utils::sha1(data);

    // 2. 内容寻址：同名文件已存在说明完全相同的对象已经写过，直接返回 id。
    //    不覆盖旧文件，这是“历史不可变”的核心保证。
    if (contains(id)) {
        return id;
    }

    // 3. 懒创建对象目录（构造函数不建目录，避免只读命令产生副作用）。
    Utils::createDirectories(directory_);
    const std::string path = Utils::join(directory_, id);

    // 4. 先写临时文件，再原子改名。这样即使写到一半失败，目录里也不会出现
    //    一个名字合法、内容却残缺的对象；.tmp 也不是 40 位十六进制，
    //    不会被 getAllIds 当成对象。
    const std::string temporaryPath = path + ".tmp";
    Utils::writeContents(temporaryPath, data);
    if (std::rename(temporaryPath.c_str(), path.c_str()) != 0) {
        std::remove(temporaryPath.c_str());
        throw GitliteException("cannot store object " + id);
    }
    return id;
}

Blob ObjectStore::readBlob(const std::string& id) const {
    // 先做通用读取与完整性校验，再确认类型，最后才反序列化。
    // 这样拿 Commit 的 id 调 readBlob 会得到明确的类型错误。
    const std::string data = readSerialized(id);
    if (!startsWith(data, "blob ")) {
        throw GitliteException("object " + id + " is not a blob");
    }
    return Blob::deserialize(data);
}

Commit ObjectStore::readCommit(const std::string& id) const {
    const std::string data = readSerialized(id);
    if (!startsWith(data, "commit ")) {
        throw GitliteException("object " + id + " is not a commit");
    }
    return Commit::deserialize(data);
}

std::string ObjectStore::getType(const std::string& id) const {
    // readSerialized 已经校验过“文件名 = 内容哈希”，这里只需看对象头。
    const std::string data = readSerialized(id);
    if (startsWith(data, "blob ")) {
        return "blob";
    }
    if (startsWith(data, "commit ")) {
        return "commit";
    }
    throw GitliteException("unknown object type: " + id);
}

bool ObjectStore::contains(const std::string& id) const {
    // id 非法时直接 false，不调用 pathOf（避免越界路径，也避免抛异常）。
    return isValidId(id) && Utils::isFile(pathOf(id));
}

std::vector<std::string> ObjectStore::getAllIds() const {
    // 目录里可能有 .tmp 等临时文件，只保留名字本身是合法对象 id 的普通文件。
    std::vector<std::string> ids;
    for (const std::string& name : listFiles(directory_)) {
        if (isValidId(name)) {
            ids.push_back(name);
        }
    }
    return ids;  // listFiles 已经排过序，这里保持字典序返回。
}

std::vector<std::string> ObjectStore::findIdsByPrefix(
    const std::string& prefix) const {
    std::vector<std::string> matches;
    // 前缀不可能比 id 本身还长。
    if (prefix.size() > GitObject::ID_LENGTH) {
        return matches;
    }
    // 空前缀会匹配全部 id；命令层解析 revision 时应保证输入非空。
    for (const std::string& id : getAllIds()) {
        if (id.compare(0, prefix.size(), prefix) == 0) {
            matches.push_back(id);
        }
    }
    return matches;
}

std::string ObjectStore::pathOf(const std::string& id) const {
    // 安全边界：只接受 40 位十六进制，才能保证拼出的路径一定在对象目录内。
    if (!isValidId(id)) {
        throw GitliteException("invalid object id: " + id);
    }
    return Utils::join(directory_, id);
}

std::string ObjectStore::readSerialized(const std::string& id) const {
    const std::string path = pathOf(id);
    if (!Utils::isFile(path)) {
        throw GitliteException("object not found: " + id);
    }
    const std::string data = Utils::readContentsAsString(path);

    // 内容寻址的完整性检查：文件名必须等于内容哈希。
    // 代价是每次读都多算一遍 SHA-1，课程规模完全可以接受。
    if (Utils::sha1(data) != id) {
        throw GitliteException("corrupt object: " + id);
    }
    return data;
}
