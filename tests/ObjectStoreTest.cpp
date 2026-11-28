/**
 * ObjectStore / Blob / Commit 的单元测试。
 *
 * 一、这个文件是什么
 * 它是一个独立的命令行测试程序，不是 testing/ 下评测用的 tester.py。
 * 目的：在还没有实现任何 gitlite 命令时，单独验证对象层是否正确——
 *   1. 项目自带的 SHA-1 是否可靠；
 *   2. Blob 的字节序列化是否与真实 git 一致、能否原样往返；
 *   3. Commit 的序列化是否确定、初始提交是否每个仓库相同、合并提交是否支持；
 *   4. ObjectStore 的写入/读取/去重/持久化/防篡改是否正常。
 *
 * 二、怎么构建和运行（默认不参与 ACMOJ 评测）
 *     cmake -B build -DGITLITE_BUILD_TESTS=ON
 *     cmake --build build
 *     ./build/object_store_tests build/object-store-tests
 * 在 CMake 的 build 目录里也可以直接 `ctest`。
 *
 * 三、安全提醒
 * 测试开始和结束都会递归删除传入的临时目录（默认 build/object-store-tests）。
 * 请只传入一次性的测试路径；main 里对 "."、".."、"/" 等危险路径做了拒绝。
 *
 * 四、测试框架
 * 没有引入外部测试库，只实现了计数的 CHECK 宏：失败时打印文件行号和表达式，
 * 跑完打印 PASS/FAIL 与通过数。这样不增加项目依赖，也便于在 OJ 环境之外运行。
 */

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#include <dirent.h>
#include <unistd.h>

#include "../include/Blob.h"
#include "../include/Commit.h"
#include "../include/GitObject.h"
#include "../include/GitliteException.h"
#include "../include/ObjectStore.h"
#include "../include/Utils.h"

namespace {

// 全局计数：g_checks 为执行的检查总数，g_failures 为失败数。
int g_checks = 0;
int g_failures = 0;

/**
 * 记录一次布尔检查。
 * 表达式以字符串形式传入（由 CHECK 宏用 #condition 生成），
 * 失败时能直接看到“哪一行、哪个条件”不成立。
 */
void check(bool condition, const char* expression, int line) {
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::cerr << "FAIL (line " << line << "): " << expression << "\n";
    }
}

/**
 * 记录一次相等检查，失败时额外打印实际值和期望值。
 * 要求 Actual/Expected 支持 operator== 和 operator<<；
 * 像 std::map 这种不能直接输出的类型用 CHECK(a == b) 代替。
 */
template <typename Actual, typename Expected>
void checkEqual(const Actual& actual, const Expected& expected,
                const char* expression, int line) {
    ++g_checks;
    if (!(actual == expected)) {
        ++g_failures;
        std::cerr << "FAIL (line " << line << "): " << expression
                  << "\n  actual:   " << actual
                  << "\n  expected: " << expected << "\n";
    }
}

// 三个便捷宏：自动带上当前行号和表达式文本。
#define CHECK(condition) check((condition), #condition, __LINE__)
#define CHECK_EQ(actual, expected) \
    checkEqual((actual), (expected), #actual " == " #expected, __LINE__)
// CHECK_THROWS 要求表达式抛出 GitliteException（用于测试坏数据被拒绝），
// 抛别的异常或没抛都算失败。
#define CHECK_THROWS(expression)                                            \
    do {                                                                    \
        bool threw = false;                                                 \
        try {                                                               \
            (void)(expression);                                             \
        } catch (const GitliteException&) {                                 \
            threw = true;                                                   \
        }                                                                   \
        check(threw, "throws GitliteException: " #expression, __LINE__);    \
    } while (false)

/**
 * 递归删除一个路径（文件或目录）。
 * 测试目录只包含对象文件，所以简单实现即可；先收集名字再删除，
 * 避免一边遍历目录一边修改目录。
 */
void removeTree(const std::string& path) {
    if (!Utils::exists(path)) {
        return;
    }
    if (!Utils::isDirectory(path)) {
        std::remove(path.c_str());
        return;
    }
    DIR* dir = opendir(path.c_str());
    if (dir != nullptr) {
        std::vector<std::string> names;
        struct dirent* entry = nullptr;
        while ((entry = readdir(dir)) != nullptr) {
            const std::string name(entry->d_name);
            if (name != "." && name != "..") {
                names.push_back(name);
            }
        }
        closedir(dir);
        for (const std::string& name : names) {
            removeTree(Utils::join(path, name));
        }
    }
    rmdir(path.c_str());
}

/**
 * 先确认项目自带的 SHA-1 实现正确，后面的 id 断言才有意义。
 * 空串和 "abc" 是 SHA-1 的标准测试向量。
 */
void testProvidedSha1() {
    // 先确认项目自带的 SHA-1 实现正确，后面的 id 才有意义。
    CHECK_EQ(Utils::sha1(""),
             std::string("da39a3ee5e6b4b0d3255bfef95601890afd80709"));
    CHECK_EQ(Utils::sha1("abc"),
             std::string("a9993e364706816aba3e25717850c26c9cd0d89d"));
}

/**
 * Blob 测试：
 *   - 序列化字节必须精确（头 + NUL + 原文）；
 *   - id 与真实 git 的 blob id 一致（独立实现算出的值）；
 *   - 空文件、二进制内容（NUL/0xFF/CRLF）能原样往返；
 *   - 坏输入被拒绝。
 */
void testBlob() {
    const std::string text = "This is a wug.\n";
    const Blob textBlob(text);
    CHECK_EQ(textBlob.getContents(), text);
    CHECK_EQ(textBlob.size(), text.size());
    // "blob 15" + NUL + 15 字节正文 = 23 字节
    CHECK_EQ(textBlob.serialize(),
             std::string("blob 15\0This is a wug.\n", 23));
    CHECK_EQ(textBlob.getId(), Utils::sha1(textBlob.serialize()));

    // 与真实 git hash-object 的结果交叉验证（由独立实现算得）。
    CHECK_EQ(textBlob.getId(),
             std::string("8653052605ddf1d788dbe0499999ecf52fa7ed92"));
    CHECK_EQ(Blob("").getId(),
             std::string("e69de29bb2d1d6434b8b29ae775ad8c2e48c5391"));
    CHECK_EQ(Blob("").serialize(), std::string("blob 0\0", 7));
    CHECK_EQ(Blob("hello\n").getId(),
             std::string("ce013625030ba8dba906f756967f9e9ca394464a"));

    // 二进制内容：NUL、0xFF、0xFE、CRLF 都必须原样保存。
    const char raw[] = {0, 1, 2, static_cast<char>(0xFF),
                        static_cast<char>(0xFE), '\r', '\n', 0};
    const std::string binary(raw, sizeof(raw));
    const Blob binaryBlob(binary);
    CHECK_EQ(binaryBlob.size(), sizeof(raw));
    CHECK_EQ(binaryBlob.getId(),
             std::string("2f5abb45413bd0c72f3b6cbc53daa2406deb6fe1"));

    // 反序列化后内容、id 都必须与原来完全一致。
    const Blob parsed = Blob::deserialize(binaryBlob.serialize());
    CHECK(parsed.getContents() == binary);
    CHECK_EQ(parsed.getId(), binaryBlob.getId());

    // 损坏的输入必须被拒绝，而不是读出半截内容。
    CHECK_THROWS(Blob::deserialize(std::string("blob 99\0short", 13)));
    CHECK_THROWS(Blob::deserialize(std::string("blob x\0hello", 12)));
    CHECK_THROWS(Blob::deserialize(std::string("commit 5\0hello", 14)));
}

/**
 * Commit 测试：
 *   - 字段访问与序列化/反序列化往返；
 *   - 初始提交（空快照、时间 0）的 id 在不同实例间必须相同；
 *   - 快照插入顺序不能影响 id；
 *   - 两个父提交、多行中文消息、无结尾换行都要支持；
 *   - 非法 blob id、坏类型头、截断数据都要被拒绝。
 */
void testCommit() {
    const Blob blobA("aaa\n");
    const Blob blobB("bbb\n");
    Commit::FileSnapshot files;
    files["a.txt"] = blobA.getId();
    files["b.txt"] = blobB.getId();

    const Commit commit(files, std::vector<std::string>(), "initial commit", 0);
    CHECK_EQ(commit.getFiles().size(), std::size_t(2));
    CHECK(commit.getParents().empty());
    CHECK(!commit.isMerge());
    CHECK_EQ(commit.getMessage(), std::string("initial commit"));
    CHECK_EQ(commit.getTimestamp(), std::time_t(0));
    CHECK_EQ(commit.getId(), Utils::sha1(commit.serialize()));

    const Commit parsed = Commit::deserialize(commit.serialize());
    CHECK_EQ(parsed.getId(), commit.getId());
    CHECK(parsed.getFiles() == commit.getFiles());
    CHECK_EQ(parsed.getMessage(), commit.getMessage());
    CHECK_EQ(parsed.getTimestamp(), commit.getTimestamp());

    // 空快照 + 时间戳 0 + "initial commit"：每个仓库的初始提交都必须得到同一个 id。
    const Commit initial(Commit::FileSnapshot(), std::vector<std::string>(),
                         "initial commit", 0);
    CHECK(initial.getFiles().empty());
    const Commit initialAgain(Commit::FileSnapshot(),
                              std::vector<std::string>(), "initial commit", 0);
    CHECK_EQ(initialAgain.getId(), initial.getId());
    CHECK_EQ(Commit::deserialize(initial.serialize()).getId(), initial.getId());

    // 快照的插入顺序不应影响序列化结果。
    Commit::FileSnapshot reversed;
    reversed["b.txt"] = blobB.getId();
    reversed["a.txt"] = blobA.getId();
    const Commit reordered(reversed, std::vector<std::string>(),
                           "initial commit", 0);
    CHECK_EQ(reordered.getId(), commit.getId());

    // 多行消息、无结尾换行、两个父提交（合并提交）。
    const Commit firstParent(files, std::vector<std::string>(), "first", 100);
    const Commit secondParent(files, std::vector<std::string>(), "second", 200);
    std::vector<std::string> parents;
    parents.push_back(firstParent.getId());
    parents.push_back(secondParent.getId());
    const std::string message = "合并 dev\n\n第二段，没有结尾换行";
    const Commit merge(files, parents, message, 1700000000);
    CHECK(merge.isMerge());
    CHECK_EQ(merge.getParent(0), firstParent.getId());
    CHECK_EQ(merge.getParent(1), secondParent.getId());
    CHECK_EQ(merge.getMessage(), message);
    CHECK_EQ(merge.getTimestamp(), std::time_t(1700000000));

    const Commit mergeParsed = Commit::deserialize(merge.serialize());
    CHECK_EQ(mergeParsed.getId(), merge.getId());
    CHECK_EQ(mergeParsed.getParents().size(), std::size_t(2));
    CHECK_EQ(mergeParsed.getParent(1), secondParent.getId());
    CHECK_EQ(mergeParsed.getMessage(), message);

    // 不合法或不完整的数据必须被拒绝。
    Commit::FileSnapshot broken;
    broken["bad.txt"] = "not-an-id";
    CHECK_THROWS(Commit(broken, std::vector<std::string>(), "bad", 0));

    std::string badType = commit.serialize();
    badType[0] = 'x';
    CHECK_THROWS(Commit::deserialize(badType));

    std::string truncated = commit.serialize();
    truncated.erase(truncated.size() - 1);
    CHECK_THROWS(Commit::deserialize(truncated));
}

/**
 * ObjectStore 测试：
 *   - 写入后 id、文件名、文件内容正确；
 *   - 重复写入幂等，不会多出对象；
 *   - Blob/Commit 都能读回，getAllIds 排序；
 *   - 前缀查询能命中；
 *   - 缺失对象、类型错读、非法 id、路径穿越都被拒绝；
 *   - 新实例能读回同一批文件（持久化）；
 *   - 对象文件被篡改后读取报错（完整性校验）。
 */
void testObjectStore(const std::string& baseDirectory) {
    const std::string directory = Utils::join(baseDirectory, "objects");
    ObjectStore store(directory);

    const Blob blob("This is a wug.\n");
    const std::string blobId = store.write(blob);
    CHECK_EQ(blobId, blob.getId());
    CHECK(store.contains(blobId));
    CHECK(Utils::isFile(Utils::join(directory, blobId)));
    CHECK_EQ(store.write(blob), blobId);  // 重复写入是幂等的
    CHECK_EQ(store.getAllIds().size(), std::size_t(1));
    CHECK_EQ(store.readBlob(blobId).getContents(), blob.getContents());
    // 落盘内容就是序列化字节，id 就是文件名。
    CHECK_EQ(Utils::readContentsAsString(store.pathOf(blobId)),
             blob.serialize());

    Commit::FileSnapshot files;
    files["wug.txt"] = blobId;
    const Commit commit(files, std::vector<std::string>(), "add wug",
                        1700000000);
    const std::string commitId = store.write(commit);
    CHECK_EQ(commitId, commit.getId());
    CHECK(store.contains(commitId));
    CHECK_EQ(store.getAllIds().size(), std::size_t(2));

    const Commit loaded = store.readCommit(commitId);
    CHECK_EQ(loaded.getId(), commitId);
    CHECK(loaded.getFiles() == files);
    CHECK_EQ(loaded.getMessage(), commit.getMessage());
    CHECK_EQ(loaded.getTimestamp(), commit.getTimestamp());

    const std::vector<std::string> ids = store.getAllIds();
    CHECK(std::is_sorted(ids.begin(), ids.end()));
    const std::vector<std::string> prefixed =
        store.findIdsByPrefix(blobId.substr(0, 8));
    CHECK(std::find(prefixed.begin(), prefixed.end(), blobId)
          != prefixed.end());

    // 不存在的对象 / 错误的类型 / 非法的 id 都不能被静默接受。
    CHECK(!store.contains("deadbeef"));
    CHECK_THROWS(store.readBlob("deadbeef"));
    CHECK_THROWS(store.readBlob(commitId));
    CHECK_THROWS(store.readCommit(blobId));
    CHECK(!store.contains("../../etc/passwd"));
    CHECK_THROWS(store.pathOf("not-an-id"));

    // 换一个 ObjectStore 实例，仍然能从同一批文件读回对象（持久化）。
    ObjectStore reopened(directory);
    CHECK_EQ(reopened.readCommit(commitId).getMessage(), commit.getMessage());
    CHECK(reopened.readBlob(blobId).getContents() == blob.getContents());

    // 对象文件被篡改后，内容与文件名不再匹配，读取必须报错。
    Utils::writeContents(store.pathOf(blobId),
                         std::string("blob 5\0hello", 12));
    CHECK_THROWS(store.readBlob(blobId));
}

} // namespace

/**
 * 测试入口。
 * 退出码：0 全部通过，1 有失败，2 测试目录不安全（拒绝删除）。
 */
int main(int argc, char* argv[]) {
    const std::string baseDirectory =
        (argc > 1) ? argv[1] : "build/object-store-tests";
    // 测试会递归删除这个目录，拒绝明显危险的路径。
    if (baseDirectory.empty() || baseDirectory == "." || baseDirectory == ".."
            || baseDirectory == "/" || baseDirectory == "\\") {
        std::cerr << "Refusing to use unsafe test directory: "
                  << baseDirectory << "\n";
        return 2;
    }

    std::cout << "Using test directory: " << baseDirectory << "\n";
    removeTree(baseDirectory);
    Utils::createDirectories(baseDirectory);

    testProvidedSha1();
    testBlob();
    testCommit();
    testObjectStore(baseDirectory);

    // 无论成功失败都清理测试目录；失败信息已经打印到 stderr。
    removeTree(baseDirectory);

    std::cout << (g_failures == 0 ? "PASS" : "FAIL") << ": "
              << (g_checks - g_failures) << "/" << g_checks
              << " checks passed\n";
    return g_failures == 0 ? 0 : 1;
}
