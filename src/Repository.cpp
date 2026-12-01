#include "../include/Repository.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <utility>
#include <vector>

#include "../include/GitliteException.h"
#include "../include/IgnoreRules.h"
#include "../include/Utils.h"

std::string Repository::getGitliteDir() {
    // main.cpp 的 checkCWD 依赖此方法，请保留。
    return ".gitlite";
}

Repository::Repository()
    : objects_(Utils::join(getGitliteDir(), "objects")) {}

bool Repository::isInitialized() const {
    return Utils::isDirectory(getGitliteDir());
}

void Repository::initialize() {
    // 1. 对象目录。createDirectories 同时会创建 .gitlite 本身。
    Utils::createDirectories(getObjectsDirectory());

    // 2. 固定的初始提交：空快照、无父提交、时间戳 0、消息 "initial commit"。
    //    这些内容在所有仓库中完全一样，因此 id 也相同（README 的明确要求）。
    const Commit initial(Commit::FileSnapshot(), std::vector<std::string>(),
                         "initial commit", 0);
    const std::string initialId = objects_.write(initial);

    // 3. master 指向初始提交，HEAD 指向 master。
    std::map<std::string, std::string> refs;
    refs["refs/heads/master"] = initialId;
    writeRefs(refs);
    writeFileAtomically(getHeadPath(), "ref: refs/heads/master\n");

    // 4. 空暂存区。写一个空文件，保证 .gitlite/index 始终存在。
    writeIndex(StagingArea());
}

std::string Repository::getObjectsDirectory() const {
    return Utils::join(getGitliteDir(), "objects");
}

std::string Repository::getIndexPath() const {
    return Utils::join(getGitliteDir(), "index");
}

std::string Repository::getHeadPath() const {
    return Utils::join(getGitliteDir(), "HEAD");
}

std::string Repository::getRefsPath() const {
    return Utils::join(getGitliteDir(), "refs");
}

std::string Repository::getHeadRefName() const {
    // HEAD 的内容形如 "ref: refs/heads/master"。
    // 本项目不支持 detached HEAD，因此只接受符号引用形式。
    const std::string head = trimLineEnding(readFileOrEmpty(getHeadPath()));
    const std::string prefix = "ref: ";
    if (head.compare(0, prefix.size(), prefix) != 0) {
        throw GitliteException("corrupt HEAD");
    }
    return head.substr(prefix.size());
}

std::string Repository::getCurrentBranch() const {
    const std::string refName = getHeadRefName();
    const std::string prefix = "refs/heads/";
    if (refName.compare(0, prefix.size(), prefix) != 0) {
        throw GitliteException("HEAD does not point to a local branch");
    }
    return refName.substr(prefix.size());
}

void Repository::setCurrentBranch(const std::string& branchName) {
    // checkout 分支时只改 HEAD；被切换到的分支头本身不移动。
    writeFileAtomically(getHeadPath(),
                        "ref: refs/heads/" + branchName + "\n");
}

std::string Repository::getHeadCommitId() const {
    // HEAD -> 分支引用 -> commit id。HEAD 不直接保存 commit id。
    const std::map<std::string, std::string> refs = readRefs();
    const std::map<std::string, std::string>::const_iterator it =
        refs.find(getHeadRefName());
    if (it == refs.end()) {
        throw GitliteException("HEAD points to a missing reference");
    }
    return it->second;
}

Commit Repository::getHeadCommit() const {
    return objects_.readCommit(getHeadCommitId());
}

void Repository::advanceCurrentBranch(const std::string& commitId) {
    // commit 只移动当前分支；HEAD 仍然指向这个分支。
    if (!ObjectStore::isValidId(commitId)) {
        throw GitliteException("invalid commit id");
    }
    std::map<std::string, std::string> refs = readRefs();
    refs[getHeadRefName()] = commitId;
    writeRefs(refs);
}

bool Repository::branchExists(const std::string& branchName) const {
    const std::map<std::string, std::string> refs = readRefs();
    return refs.count("refs/heads/" + branchName) != 0;
}

std::string Repository::getBranchCommitId(const std::string& branchName) const {
    const std::map<std::string, std::string> refs = readRefs();
    const std::map<std::string, std::string>::const_iterator it =
        refs.find("refs/heads/" + branchName);
    if (it == refs.end()) {
        throw GitliteException("branch not found: " + branchName);
    }
    return it->second;
}

void Repository::setBranchCommitId(const std::string& branchName,
                                   const std::string& commitId) {
    if (!ObjectStore::isValidId(commitId)) {
        throw GitliteException("invalid commit id");
    }
    std::map<std::string, std::string> refs = readRefs();
    refs["refs/heads/" + branchName] = commitId;
    writeRefs(refs);
}

std::vector<std::string> Repository::listBranches() const {
    const std::string prefix = "refs/heads/";
    std::vector<std::string> branches;
    // std::map 的迭代顺序就是 key 的字典序，所以结果天然有序。
    for (const auto& entry : readRefs()) {
        if (entry.first.compare(0, prefix.size(), prefix) == 0) {
            branches.push_back(entry.first.substr(prefix.size()));
        }
    }
    return branches;
}

void Repository::removeBranch(const std::string& branchName) {
    std::map<std::string, std::string> refs = readRefs();
    // 只删引用；分支曾经指向的提交、Blob 仍留在对象库里。
    if (refs.erase("refs/heads/" + branchName) == 0) {
        throw GitliteException("branch not found: " + branchName);
    }
    writeRefs(refs);
}

std::vector<std::string> Repository::listBranchLabels() const {
    const std::string localPrefix = "refs/heads/";
    const std::string remotePrefix = "refs/remotes/";
    std::vector<std::string> labels;

    for (const auto& entry : readRefs()) {
        if (entry.first.compare(0, localPrefix.size(), localPrefix) == 0) {
            labels.push_back(entry.first.substr(localPrefix.size()));
        } else if (entry.first.compare(0, remotePrefix.size(),
                                       remotePrefix) == 0) {
            // 远程跟踪分支按 "origin/master" 的形式显示。
            labels.push_back(entry.first.substr(remotePrefix.size()));
        }
    }

    // 两类引用名的前缀不同，拼接后不再有序，必须按显示名重新排序。
    std::sort(labels.begin(), labels.end());
    return labels;
}

bool Repository::tagExists(const std::string& tagName) const {
    const std::map<std::string, std::string> refs = readRefs();
    return refs.count("refs/tags/" + tagName) != 0;
}

std::string Repository::getTagCommitId(const std::string& tagName) const {
    const std::map<std::string, std::string> refs = readRefs();
    const std::map<std::string, std::string>::const_iterator it =
        refs.find("refs/tags/" + tagName);
    if (it == refs.end()) {
        throw GitliteException("tag not found: " + tagName);
    }
    return it->second;
}

void Repository::setTagCommitId(const std::string& tagName,
                                const std::string& commitId) {
    if (!ObjectStore::isValidId(commitId)) {
        throw GitliteException("invalid commit id");
    }
    std::map<std::string, std::string> refs = readRefs();
    refs["refs/tags/" + tagName] = commitId;
    writeRefs(refs);
}

std::vector<std::string> Repository::listTags() const {
    const std::string prefix = "refs/tags/";
    std::vector<std::string> tags;
    for (const auto& entry : readRefs()) {
        if (entry.first.compare(0, prefix.size(), prefix) == 0) {
            tags.push_back(entry.first.substr(prefix.size()));
        }
    }
    return tags;
}

std::vector<std::string> Repository::getAllRefCommitIds() const {
    std::vector<std::string> ids;
    // refs 里只有“引用名 -> 提交 id”，global-log 不需要关心引用类型，
    // 先全部收集，再由调用方沿父提交遍历去重。
    for (const auto& entry : readRefs()) {
        ids.push_back(entry.second);
    }
    return ids;
}

bool Repository::tryResolveCommit(const std::string& revision,
                                  std::string& commitId) const {
    if (revision.empty()) {
        return false;
    }

    // 1. 标签名优先：即使该名字同时也是某个提交 id 的前缀，也按标签解析。
    if (tagExists(revision)) {
        commitId = getTagCommitId(revision);
        return true;
    }

    // 2. 提交 id 前缀。findIdsByPrefix 返回的 id 已按字典序排列，
    //    因此第一个类型为 commit 的候选就是“字典序最小的匹配提交”。
    const std::vector<std::string> candidates =
        objects_.findIdsByPrefix(revision);
    for (const std::string& candidate : candidates) {
        if (objects_.getType(candidate) == "commit") {
            commitId = candidate;
            return true;
        }
    }
    return false;
}

StagingArea Repository::readIndex() const {
    return StagingArea::deserialize(readFileOrEmpty(getIndexPath()));
}

void Repository::writeIndex(const StagingArea& index) {
    writeFileAtomically(getIndexPath(), index.serialize());
}

ObjectStore& Repository::objects() {
    return objects_;
}

const ObjectStore& Repository::objects() const {
    return objects_;
}

Commit Repository::readCommit(const std::string& commitId) const {
    return objects_.readCommit(commitId);
}

Blob Repository::readBlob(const std::string& blobId) const {
    return objects_.readBlob(blobId);
}

bool Repository::isIgnored(const std::string& filename) const {
    // README 要求每次启动命令时读取当前目录最新的 .gitliteignore；
    // 这里不做缓存，由调用方按需判断。
    return IgnoreRules::loadFromFile(".gitliteignore").isIgnored(filename);
}

std::map<std::string, std::string> Repository::readRefs() const {
    std::map<std::string, std::string> refs;
    const std::string data = readFileOrEmpty(getRefsPath());

    std::size_t pos = 0;
    while (pos < data.size()) {
        const std::size_t endOfLine = data.find('\n', pos);
        std::string line = (endOfLine == std::string::npos)
                               ? data.substr(pos)
                               : data.substr(pos, endOfLine - pos);
        pos = (endOfLine == std::string::npos) ? data.size() : endOfLine + 1;

        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty()) {
            continue;
        }

        const std::size_t space = line.find(' ');
        if (space == std::string::npos) {
            throw GitliteException("corrupt refs file");
        }
        const std::string refName = line.substr(0, space);
        const std::string commitId = line.substr(space + 1);
        if (refName.empty() || !ObjectStore::isValidId(commitId)) {
            throw GitliteException("corrupt refs file");
        }
        refs[refName] = commitId;
    }
    return refs;
}

void Repository::writeRefs(
    const std::map<std::string, std::string>& refs) const {
    std::string data;
    for (const auto& entry : refs) {
        data += entry.first + " " + entry.second + "\n";
    }
    writeFileAtomically(getRefsPath(), data);
}

std::string Repository::readFileOrEmpty(const std::string& path) {
    if (!Utils::isFile(path)) {
        return std::string();
    }
    return Utils::readContentsAsString(path);
}

std::string Repository::trimLineEnding(const std::string& text) {
    std::string result = text;
    while (!result.empty()
           && (result.back() == '\n' || result.back() == '\r')) {
        result.pop_back();
    }
    return result;
}

void Repository::writeFileAtomically(const std::string& path,
                                     const std::string& content) {
    const std::string temporaryPath = path + ".tmp";
    Utils::writeContents(temporaryPath, content);

#ifdef _WIN32
    // Windows 的 rename 默认不能覆盖已有文件；这里先删目标再改名。
    // Linux 上 rename 本身会原子替换，不需要这一步。
    std::remove(path.c_str());
#endif

    if (std::rename(temporaryPath.c_str(), path.c_str()) != 0) {
        std::remove(temporaryPath.c_str());
        throw GitliteException("cannot write " + path);
    }
}
