cmake_minimum_required(VERSION 3.10)
project(gitlite LANGUAGES CXX)

# 项目使用 C++14：std::to_string、range-for、std::map 等都已满足；
# 不依赖 C++17 的 std::filesystem，避免在较旧的评测环境里需要额外链接。
set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 除 main.cpp 外的实现集中编成静态库，原因：
#   1. 主程序只负责命令行解析（main.cpp 不可修改），业务实现都在库里；
#   2. 单元测试可以直接链接同一个库，不需要把源文件列两遍；
#   3. 以后新增命令实现文件时，只需往这里加一行。
add_library(gitlite_core STATIC
    src/Utils.cpp
    src/GitliteException.cpp
    src/GitObject.cpp
    src/Blob.cpp
    src/Commit.cpp
    src/CommitFormatter.cpp
    src/ObjectStore.cpp
    src/StagingArea.cpp
    src/IgnoreRules.cpp
    src/Repository.cpp
    src/WorkingTree.cpp
    src/StatusReport.cpp
    src/CheckoutService.cpp
    src/MergeService.cpp
    src/DiffService.cpp
    src/SomeObj.cpp
)
target_include_directories(gitlite_core
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

# 评测要求可执行文件位于 build/gitlite；单配置生成器下 add_executable
# 默认就输出到 build/ 根目录。main.cpp 只调用 SomeObj，不直接操作对象库。
add_executable(gitlite main.cpp)
target_link_libraries(gitlite PRIVATE gitlite_core)

# 对象库单元测试默认不构建，避免影响 ACMOJ 的编译时间与产物。
# 本地验证：
#     cmake -B build -DGITLITE_BUILD_TESTS=ON
#     cmake --build build
#     ./build/object_store_tests build/object-store-tests
# 或在 build 目录下执行 ctest。
option(GITLITE_BUILD_TESTS "Build Blob/Commit/ObjectStore unit tests" OFF)
if(GITLITE_BUILD_TESTS)
    add_executable(object_store_tests tests/ObjectStoreTest.cpp)
    target_link_libraries(object_store_tests PRIVATE gitlite_core)
    enable_testing()
    add_test(NAME object_store_tests
             COMMAND object_store_tests
                     ${CMAKE_CURRENT_BINARY_DIR}/object-store-tests)
endif()


# ==================== ACMOJ 配置（请勿删除）====================
# ACMOJ 的 Git 评测会从仓库根目录读取名为 code 的编译产物。
# 上方必须已经通过 add_executable(gitlite ...) 创建 gitlite 目标。
# 每次构建 gitlite 后，把可执行文件复制到仓库根目录的 code。
add_custom_command(
    TARGET gitlite POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "$<TARGET_FILE:gitlite>"
            "${CMAKE_SOURCE_DIR}/code"
    COMMENT "Copying gitlite executable to ACMOJ artifact: code"
    VERBATIM
)
# ================== ACMOJ 配置结束（请勿删除）==================
