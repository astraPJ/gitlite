#include "../include/StagingArea.h"

#include "../include/GitObject.h"
#include "../include/GitliteException.h"

bool StagingArea::hasStagedChanges() const {
    return !additions_.empty() || !removals_.empty();
}

bool StagingArea::isStagedAddition(const std::string& filename) const {
    return additions_.count(filename) != 0;
}

bool StagingArea::isStagedRemoval(const std::string& filename) const {
    return removals_.count(filename) != 0;
}

void StagingArea::stageAddition(const std::string& filename,
                                const std::string& blobId) {
    if (filename.empty() || !GitObject::isValidId(blobId)) {
        throw GitliteException("invalid staging entry");
    }
    // 同一文件只能有一个标记：添加会覆盖删除。
    removals_.erase(filename);
    additions_[filename] = blobId;
}

void StagingArea::stageRemoval(const std::string& filename) {
    if (filename.empty()) {
        throw GitliteException("invalid staging entry");
    }
    additions_.erase(filename);
    removals_.insert(filename);
}

void StagingArea::unstage(const std::string& filename) {
    additions_.erase(filename);
    removals_.erase(filename);
}

void StagingArea::clear() {
    additions_.clear();
    removals_.clear();
}

std::string StagingArea::serialize() const {
    std::string data;
    for (const auto& entry : additions_) {
        data += "add " + entry.second + " " + entry.first + "\n";
    }
    for (const std::string& name : removals_) {
        data += "remove " + name + "\n";
    }
    return data;
}

StagingArea StagingArea::deserialize(const std::string& data) {
    StagingArea index;
    std::size_t pos = 0;
    while (pos < data.size()) {
        const std::size_t endOfLine = data.find('\n', pos);
        std::string line = (endOfLine == std::string::npos)
                               ? data.substr(pos)
                               : data.substr(pos, endOfLine - pos);
        pos = (endOfLine == std::string::npos) ? data.size() : endOfLine + 1;

        // 兼容 Windows 行尾；只去掉一个 \r，文件名里的其他字符保持原样。
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty()) {
            continue;
        }

        if (line.compare(0, 4, "add ") == 0) {
            // "add " + 40 位 id + 空格 + 文件名
            if (line.size() < 4 + GitObject::ID_LENGTH + 2) {
                throw GitliteException("corrupt index: bad add entry");
            }
            const std::string blobId = line.substr(4, GitObject::ID_LENGTH);
            if (line[4 + GitObject::ID_LENGTH] != ' '
                    || !GitObject::isValidId(blobId)) {
                throw GitliteException("corrupt index: bad add entry");
            }
            index.stageAddition(line.substr(4 + GitObject::ID_LENGTH + 1),
                                blobId);
        } else if (line.compare(0, 7, "remove ") == 0) {
            if (line.size() == 7) {
                throw GitliteException("corrupt index: empty removal name");
            }
            index.stageRemoval(line.substr(7));
        } else {
            throw GitliteException("corrupt index: unknown entry");
        }
    }
    return index;
}
