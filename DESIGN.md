# Gitlite 设计文档

本文说明 gitlite 的类结构、关键流程与持久化格式。当前实现覆盖：

- 对象层：`GitObject`、`Blob`、`Commit`、`ObjectStore`；
- 仓库层：`Repository`（HEAD、引用、暂存区、对象库的统一入口）；
- 命令层：`init`、`add`、`commit`、`rm`（Subtask1），`log`、`global-log`、`tag`（Subtask2），
  `status`、`branch`、`rm-branch`（Subtask3），`checkout`、`reset`（Subtask4），
  `merge`（Subtask5），以及 Bonus-2 的 `diff`、`show`；
- 辅助组件：`StagingArea`、`WorkingTree`、`StatusReport`、`CheckoutService`、
  `MergeService`、`DiffService`、`IgnoreRules`、`CommitFormatter`。

尚未实现：Bonus-1 的远程命令（`add-remote`、`rm-remote`、`push`、`fetch`、`pull`）。
这些命令的接口仍保留在 `SomeObj` 中。

---

## 1. 总体分层

```text
main.cpp（不可修改的评测入口）
   │
   ▼
SomeObj（命令门面：错误检查顺序、错误消息、输出）
   │
   ▼
Repository（仓库状态门面）
   ├── ObjectStore      .gitlite/objects 下的 Blob / Commit
   ├── refs 文件         HEAD、本地分支、标签、远程跟踪分支
   ├── StagingArea      .gitlite/index
   └── IgnoreRules      .gitliteignore（工作目录文件，每次现读）

WorkingTree               工作目录根目录的普通文件视图（枚举 / 读取 / 写入 / 内容哈希）
StatusReport              status 的分类、排序与输出格式
CheckoutService           切换提交快照（checkout/reset/快进共用）与单文件检出
MergeService              找分割点、三路比较、冲突内容生成
DiffService               按行 LCS 生成 unified diff 文本
CommitFormatter           把 Commit 渲染成 log/global-log 的文本
Utils（课程提供）         SHA-1、整文件读写、目录、stat 判断
```

各层职责：

| 层 | 负责 | 不负责 |
|---|---|---|
| `SomeObj` | 命令参数的业务顺序、规范错误消息、输出去向 | 对象/引用的具体存储 |
| `Repository` | 仓库状态读取与修改、路径、引用解析、不变量 | 打印、`exit`、命令语义 |
| `ObjectStore` | 不可变对象的序列化与持久化 | 分支、暂存区、历史遍历 |
| `StagingArea` | 下一次提交的增量 | 文件内容存储 |
| `WorkingTree` | 工作目录有哪些普通文件、内容是什么、写/删工作文件 | 是否跟踪 / 暂存 / 忽略 |
| `StatusReport` | status 五个小节的分类、排序与文本 | 修改仓库状态 |
| `CheckoutService` | 未跟踪挡路检查、快照写出/删除、单文件检出 | HEAD/分支/index、错误消息 |
| `MergeService` | 分割点、三路比较、冲突内容、合并所需的工作目录改动 | 引用移动、提交创建、错误消息 |
| `DiffService` | 行切分、LCS 编辑序列、hunk 切分与 unified diff 文本 | 选哪些文件比较、错误消息 |
| `IgnoreRules` | `.gitliteignore` 的解析与匹配 | 判断文件是否被跟踪 |
| `CommitFormatter` | 单条提交的文本格式 | 决定输出哪些提交 |

这样拆分的目标是：**命令层只关心“用户看到什么”，仓库层只关心“仓库现在是什么状态”**，避免把上千行逻辑堆在 `SomeObj.cpp` 中。

---

## 2. 类定义与成员

### 2.1 `GitObject`（`include/GitObject.h` / `src/GitObject.cpp`）

所有不可变对象的抽象基类。

| 成员 | 作用 |
|---|---|
| `static const std::size_t ID_LENGTH = 40` | 对象 id 的固定长度 |
| `mutable std::string id_` | `getId()` 的懒计算缓存；对象构造后不再变化，因此缓存永远有效 |

主要接口：

- `virtual std::string type() const`：返回 `"blob"` / `"commit"`；
- `virtual std::string serialize() const`：返回 `"<type> <body 字节数>\0<body>"`；
- `const std::string& getId() const`：首次调用时计算 `SHA-1(serialize())` 并缓存；
- `isValidId()`：校验 40 位十六进制；
- `makeHeader()` / `parseHeader()`：对象头的生成与解析。

对象 id 完全由内容决定，因此同样的文件内容、同样的提交信息在任何仓库都会得到同一个 id。这也是初始提交 id 在所有仓库相同的原因。

### 2.2 `Blob`（`include/Blob.h` / `src/Blob.cpp`）

| 成员 | 作用 |
|---|---|
| `std::string contents_` | 文件的原始字节，逐字节保存 |

- 不保存文件名；文件名属于 `Commit::FileSnapshot`。
- 默认构造 `Blob("")` 表示空文件。
- 序列化为 `"blob <字节数>\0<内容>"`，不补换行、不转换 CRLF。
- 同一份内容被多个文件/提交引用时只存一份 Blob。

### 2.3 `Commit`（`include/Commit.h` / `src/Commit.cpp`）

| 成员 | 作用 |
|---|---|
| `FileSnapshot files_` | `std::map<文件名, Blob id>`，提交后的完整扁平快照 |
| `std::vector<std::string> parents_` | 父提交 id，0/1/2 个，顺序有意义 |
| `std::string message_` | 提交信息，可包含换行 |
| `std::time_t timestamp_` | Unix 时间戳（秒） |

- 用 `std::map` 而不是 `unordered_map`：序列化顺序只由文件名决定，保证相同快照得到相同 id。
- 构造函数校验：文件名非空、不含 `/`、反斜杠、换行；blob id / 父 id 合法；父提交不超过两个。
- 序列化：

```text
commit <body 长度>\0
parent <id>\n              （0~2 行，按父提交顺序）
timestamp <秒数>\n
file <blob id> <文件名>\n   （按文件名升序）
message <消息字节数>\n<消息原文>
```

消息放在最后并用长度标记，因此可以包含换行和任意字节，也不依赖消息是否以换行结尾。

### 2.4 `ObjectStore`（`include/ObjectStore.h` / `src/ObjectStore.cpp`）

| 成员 | 作用 |
|---|---|
| `std::string directory_` | 对象库目录，默认 `.gitlite/objects` |

主要接口：

| 接口 | 作用 |
|---|---|
| `write(const GitObject&)` | 序列化 → SHA-1 → 已存在则返回 id → 写 `<id>.tmp` → rename 成 `<id>` |
| `readBlob` / `readCommit` | 读取、校验哈希、检查类型后反序列化 |
| `getType(id)` | 返回 `"blob"` / `"commit"`，用于 revision 前缀过滤 |
| `contains(id)` | 对象文件是否存在 |
| `getAllIds()` | 列出全部对象 id（排序），供 push/fetch 复制用 |
| `findIdsByPrefix(prefix)` | 返回前缀匹配的对象 id（排序），供 revision 解析用 |
| `pathOf(id)` | 校验 id 后拼出对象文件路径，防止路径穿越 |

写入是内容寻址的：id 既是文件名也是内容指纹。重复写入同一个对象直接返回，不覆盖旧文件。读取时重新计算 SHA-1 与文件名比对，发现篡改或损坏就抛 `GitliteException`。

### 2.5 `StagingArea`（`include/StagingArea.h` / `src/StagingArea.cpp`）

| 成员 | 作用 |
|---|---|
| `Additions additions_` | `std::map<文件名, Blob id>`，待添加/修改 |
| `Removals removals_` | `std::set<文件名>`，待删除 |

- 同一个文件不能同时在两个集合中：`stageAddition` 清删除标记，`stageRemoval` 清添加标记，`unstage` 两者都清。
- 只保存 blob id，不保存文件内容；内容在 `add` 时已经写进对象库，Commit 使用的是那一刻的内容。
- 序列化为：

```text
add <40 位 blob id> <文件名>
remove <文件名>
```

先输出 additions（按文件名），再输出 removals（按文件名），顺序确定。

### 2.6 `IgnoreRules`（`include/IgnoreRules.h` / `src/IgnoreRules.cpp`）

| 成员 | 作用 |
|---|---|
| `std::vector<Rule> rules_` | 按文件顺序保存的规则 |
| `Rule::negated` | 行首 `!`，匹配后把状态改为“不忽略” |
| `Rule::tokens` | 模式被拆成 `LITERAL` / `STAR` / `QUESTION` 三种 token |

- 每行一条规则；空行、`#` 注释、`\#` / `\!` 转义、`*`、`?`、行首 `!`、行首 `/` 均按 README 实现。
- 除行末一个 `\r` 外不裁剪空格。
- `isIgnored()` 顺序遍历全部规则，**最后一条匹配的规则**决定结果。

### 2.7 `Repository`（`include/Repository.h` / `src/Repository.cpp`）

| 成员 | 作用 |
|---|---|
| `ObjectStore objects_` | 绑定 `.gitlite/objects` 的对象库 |

关键私有方法：

| 方法 | 作用 |
|---|---|
| `readRefs()` / `writeRefs()` | 读/写 `.gitlite/refs` 整个引用表 |
| `readFileOrEmpty()` | 文件不存在时返回空串（用于尚未建立的 HEAD/index） |
| `trimLineEnding()` | 去掉 HEAD 末尾换行 |
| `writeFileAtomically()` | 先写 `.tmp` 再 rename；Windows 先删目标以支持覆盖 |

公开接口按职责分组：

- 初始化：`initialize()`；
- HEAD/分支：`getHeadRefName`、`getCurrentBranch`、`setCurrentBranch`、`getHeadCommitId`、`getHeadCommit`、`advanceCurrentBranch`、`branchExists`、`getBranchCommitId`、`setBranchCommitId`、`removeBranch`、`listBranches`、`listBranchLabels`；
- 标签：`tagExists`、`getTagCommitId`、`setTagCommitId`、`listTags`；
- 全局引用：`getAllRefCommitIds`（供 global-log）；
- revision：`tryResolveCommit`（标签名优先，其次提交 id 前缀）；
- 暂存区：`readIndex`、`writeIndex`；
- 对象：`objects()`、`readCommit`、`readBlob`；
- ignore：`isIgnored`（每次重新读取 `.gitliteignore`）。

`listBranches` 只返回本地分支（`refs/heads/`），供 `branch`/`checkout` 使用；
`listBranchLabels` 额外包含远程跟踪分支（`refs/remotes/` 显示为 `origin/master`），
并按显示名字典序排序，专供 `status` 的 Branches 小节。

`Repository` 不打印任何内容、不调用 `exit`，也不实现历史遍历；它只负责持久化状态和引用解析。

### 2.8 `CommitFormatter`（`include/CommitFormatter.h` / `src/CommitFormatter.cpp`）

无状态工具类：

- `formatEntry(const Commit&)`：生成一条完整的日志文本，包括 `===`、`commit`、可选的 `Merge:`、`Date:`、消息和末尾空行；
- `formatTimestamp(std::time_t)`：按运行环境本地时区生成 `Sun Nov 09 20:00:05 2025 +0800` 形式的时间。

时区偏移通过 `localtime` 与 `gmtime` 的“朴素秒数”相减得到，不依赖 `strftime("%z")` 或 locale；星期/月份使用固定英文缩写。这样 Linux/WSL 和本地调试环境都能得到稳定格式。

### 2.9 `SomeObj`（`include/SomeObj.h` / `src/SomeObj.cpp`）

命令门面，本身不保存状态。每个命令负责：

1. 按规范规定的顺序检查错误；
2. 调用 `Repository` / `StagingArea` / `ObjectStore`；
3. 打印规定输出（成功命令通常不输出）。

对象层的 `GitliteException` 表示仓库内部损坏或程序 bug，命令层不把它翻译成用户错误消息。

### 2.10 `WorkingTree`（`include/WorkingTree.h` / `src/WorkingTree.cpp`）

无状态类，描述当前工作目录（仓库根目录）的文件视图：

| 接口 | 作用 |
|---|---|
| `listFiles()` | 根目录下所有普通文件名，按字典序；目录（含 `.gitlite`）不列出 |
| `isFile(name)` | 该相对路径是否是根目录下的普通文件 |
| `readFile(name)` | 读取原始字节（不解码、不转换换行） |
| `writeFile(name, contents)` | 创建/覆盖工作文件（二进制安全，checkout/reset 写回 Blob 用） |
| `removeFile(name)` | 删除普通工作文件；不存在时什么也不做（快照切换删除文件用） |
| `blobIdOf(name)` | 内容对应的 Blob id，只在内存中构造并哈希，不写对象库 |

目录枚举显式使用 `Utils::isFile`（即 `stat` + `S_ISREG`）判断，而不依赖
`dirent.d_type`：部分文件系统会返回 `DT_UNKNOWN`，只认 `DT_REG` 会漏文件。

`blobIdOf` 让 `status` 能在**不产生任何仓库副作用**的前提下列出“工作文件是否改动”。
`writeFile`/`removeFile` 只被 `CheckoutService` 调用，命令层仍然不直接碰文件系统。

### 2.11 `StatusReport`（`include/StatusReport.h` / `src/StatusReport.cpp`）

`status` 命令的完整结果：一个值对象 + 一个静态构造函数 + 一个渲染函数。

```cpp
static StatusReport build(const Repository&, const WorkingTree&);  // 只读地计算
std::string render() const;                                       // 唯一的输出格式
```

内部成员与对应小节：

| 成员 | 小节 | 顺序 |
|---|---|---|
| `branches_` / `currentBranch_` | `Branches`（当前分支名前加 `*`） | 分支名字典序，`*` 不参与排序 |
| `stagedFiles_` | `Staged Files` | 文件名字典序 |
| `removedFiles_` | `Removed Files` | 文件名字典序 |
| `modifications_` | `Modifications Not Staged For Commit` | 文件名字典序，后缀不参与排序 |
| `untrackedFiles_` | `Untracked Files` | 文件名字典序 |

分类规则（细节见第 4.8 节）：

- `Modifications` 每个路径只出现一次：暂存过就与**暂存区的 Blob** 比，否则与
  **当前提交的 Blob** 比；文件存在但内容不同 → ` (modified)`，文件不存在 → ` (deleted)`；
  已暂存待删除的路径不进入本节。
- `Untracked` 排除“已暂存待添加”和“被当前提交正常跟踪”的路径，以及被 ignore 的路径；
  唯一例外是“当前提交跟踪 → 暂存删除 → 又被重新创建”的同名文件，必须显示且不受 ignore 影响。

`render()` 负责唯一一处格式：标题行 + 条目 + 小节之间恰好一个空行，
最后一个小节后不再输出额外空行。

### 2.12 `CheckoutService`（`include/CheckoutService.h` / `src/CheckoutService.cpp`）

`checkout [branch]`、`reset [revision]` 与 `merge` 的快进共用的“切换快照”逻辑。
构造时绑定 `Repository` 与 `WorkingTree`（都只持有引用），本身不保存可变状态：

| 接口 | 作用 |
|---|---|
| `hasUntrackedFileInTheWay(current, target)` | 只读检查目标快照是否会被未跟踪文件挡住 |
| `switchToSnapshot(current, target)` | 写目标快照的文件、删当前提交独有文件 |
| `checkoutFile(commit, filename)` | 单文件检出；目标提交没有该文件时返回 `false` |

设计要点：

1. **错误检查与修改分离。** `hasUntrackedFileInTheWay` 不写任何东西，
   命令层先调用它，失败时直接报错，保证“出错不得修改工作目录/HEAD/暂存区”。
2. **checkout 与 reset 真正复用。** 两者只差最后一步：checkout 改 HEAD 指向分支，
   reset 移动当前分支头；写工作目录、清暂存区完全一致。`merge` 的快进就是
   “检出给定分支头的完整快照 + 移动当前分支指针”，因此直接复用这两个接口。
3. **只报告、不打印。** 错误消息仍由 `SomeObj` 按 README 的顺序与文字输出，
   本类只返回布尔结果，保持仓库层“不打印、不 exit”的约束。

未跟踪挡路的判定（细节见第 4.11 节）：目标快照里的路径同时满足
“当前提交不跟踪、未暂存待添加、工作目录存在该普通文件、未被 ignore”时才算挡路。

### 2.13 `MergeService`（`include/MergeService.h` / `src/MergeService.cpp`）

`merge` 的算法核心。构造时绑定 `Repository` 与 `WorkingTree`，只保存引用。

| 接口 | 作用 |
|---|---|
| `findSplitPoint(current, given)` | 按确定性 BFS 规则求分割点提交 id |
| `planMerge(base, current, given)` | 只读地算出合并结果快照与要写/删/冲突的路径 |
| `hasUntrackedFileInTheWay(current, plan)` | 只读检查本次合并会写/覆盖的路径是否被未跟踪文件挡住 |
| `apply(current, given, plan)` | 写工作目录、生成冲突 Blob，返回最终快照 |

`Plan` 的四个字段：

| 字段 | 含义 |
|---|---|
| `result` | 合并后的完整快照（默认继承当前提交；冲突路径在 `apply` 时替换为冲突 Blob） |
| `writes` | 需要写入给定版本的工作文件路径 |
| `deletes` | 需要从工作目录删除的路径（当前跟踪、给定已删除） |
| `conflicts` | 需要写入冲突标记的路径 |

设计要点：

1. **规划与执行分离。** `planMerge` 不写文件、不写对象，因此未跟踪检查
   一定发生在任何修改之前；`apply` 只在检查通过后执行。
2. **以当前快照为基准做增量。** 结果快照先复制当前提交，只有“当前未改、给定改了”
   （规则 1/5/6）与冲突（规则 8）会修改它；这样规则 2/3/4/7 自然“保持当前”，
   与 README 的“只写入实际需要改变的路径”一致。
3. **冲突内容在这里生成。** 三条标记行、缺失侧视为空、非换行结尾补 `\n`、
   整体以 `>>>>>>>` 后的换行结束；冲突内容作为普通 Blob 写入对象库，
   与工作目录写出的内容完全一致，所以合并后 `status` 是干净的。
4. **不负责引用与提交。** 合并提交（两个父、消息、时间）由命令层创建；
   快进则复用 `CheckoutService`，本类不碰 HEAD/分支/index。

### 2.14 `DiffService`（`include/DiffService.h` / `src/DiffService.cpp`）

`diff` 与 `show` 共用的按行比较与 unified diff 渲染。全部是静态函数，不保存状态：

| 接口 | 作用 |
|---|---|
| `diffSnapshots(repo, oldFiles, newFiles)` | 两个提交快照：文件名并集逐个比较 |
| `diffAgainstWorkingTree(repo, oldFiles, tree)` | 一个提交与工作目录：只遍历该提交跟踪的文件 |
| `diffFile(name, oldExists, oldContents, newExists, newContents)` | 单文件 diff；内容相同返回空串 |

内部实现（`src/DiffService.cpp` 的匿名命名空间）：

1. **行切分**：按 `'\n'` 切分，每个元素保留行尾 `'\n'`。于是 LCS 直接按原始字节比较：
   CRLF 的 `"...\r\n"` 与 LF 的 `"...\n"` 不相等，`'\r'` 也原样进入输出；
   空内容得到 0 行，与“空文件”统一。
2. **LCS 编辑序列**：`dp[i][j] = LCS(old[i..], new[j..])` 从后往前填表。回溯时
   两侧当前行相同时输出上下文行；否则在 `dp[i+1][j] >= dp[i][j+1]` 时删除旧行，
   否则添加新行。**相等时优先删除旧行**就是 README 要求的唯一性规则
   （`diff-tie-old/new` 用例专门验证）。
3. **hunk 切分**：相邻的删除/添加（没有上下文分隔）算一个变更块；两个变更块之间
   ≤ 6 个未修改行时合并成一个 hunk，否则拆开；每个 hunk 前后各取 3 行上下文。
4. **行号与零行侧**：hunk 内按“是否消耗旧/新行”统计 `oldCount/newCount`，
   起始行取该侧第一行的真实行号；某一侧行数为 0 时才写 0
   （整文件新增 `-0,0`、整文件删除 `+0,0`）。
5. **无末尾换行**：行内容不以 `'\n'` 结尾时，先补一个 `'\n'` 结束该输出行，
   再额外输出一行 `\ No newline at end of file`（上下文行同样适用）。

`diff --gitlite`、`---`（新增为 `/dev/null`）、`+++`（删除为 `/dev/null`）
三行文件头总是输出；新增/删除空文件因为没有行，所以只有文件头、没有 hunk。

本类只读仓库、不打印、不改任何状态；错误消息（revision 解析失败等）由命令层负责。

---

## 3. 持久化设计

### 3.1 目录布局

```text
.gitlite/
├── HEAD      # "ref: refs/heads/master"
├── refs      # 所有引用，一行一个
├── index     # 暂存区
└── objects/  # 对象文件，文件名 = 40 位对象 id
```

### 3.2 `HEAD`

内容：

```text
ref: refs/heads/master
```

HEAD 只记录“当前在哪个分支”，不直接记录 commit id。解析当前提交需要两步：

```text
HEAD → refs/heads/master → 该行中的 commit id
```

这样 `commit` 知道该推进哪个分支，`checkout` 只需要改 HEAD，`reset` 只需要改当前分支。本项目不支持 detached HEAD。

### 3.3 `refs`

单文件保存所有引用：

```text
refs/heads/master              6a93caaf...（40 位）
refs/heads/dev                 3e8bf1d7...
refs/tags/v1                   86530526...
refs/remotes/origin/master     4975af1...
```

选择单文件而不是“一个引用一个文件”的原因：

- 远程跟踪分支名是 `origin/master`，含 `/`；如果按文件路径存储，`分支 origin`（文件）和 `origin/master`（要求 origin 是目录）会冲突；
- 单文件以完整引用名作为字符串 key，`origin`、`origin/master`、`a/b`、`a.b` 都只是不同的 key；
- 修改多个引用时可以先写 `refs.tmp` 再整体 `rename`，避免半写状态。

读取时整体解析成 `std::map<std::string, std::string>`，key 的字典序天然满足 `branch` / `tag` 的有序输出。

### 3.4 `index`

```text
add <40 位 blob id> <文件名>
remove <文件名>
```

`add` 行按文件名升序、`remove` 行按文件名升序；同一文件不能同时出现。空 index 是空文件。

### 3.5 `objects/`

对象文件内容就是序列化字节，文件名是 id：

```text
Blob:   b"blob 15\x00This is a wug.\n"
Commit: b"commit 37\x00timestamp 0\nmessage 14\ninitial commit"
```

- Blob 与 Commit 共用同一个目录，靠对象头区分；
- 一个对象一个文件，扁平布局。如果对象数量很大，可以把 `pathOf` 改为 `ab/cdef...` 两级目录并让 `getAllIds` 递归，外部接口不变；
- 写入时先写 `<id>.tmp` 再 rename；读取时重新计算 SHA-1 校验内容。

初始提交固定为：空快照、无父提交、时间戳 0、消息 `initial commit`。因此任何仓库的初始提交 id 都相同。

### 3.6 `.gitliteignore`

它是**工作目录里的普通文件**，不属于 `.gitlite` 仓库状态；每次执行命令时重新读取（README 要求）。它自己没有单独的类状态，`IgnoreRules` 只是临时解析结果。

---

## 4. 命令流程

### 4.1 `init`

1. 若 `.gitlite` 已存在，报 `A Gitlite version-control system already exists in the current directory.`；
2. 创建 `.gitlite/objects`；
3. 写入固定初始提交；
4. `refs` 写入 `refs/heads/master` → 初始提交 id；
5. `HEAD` 写入 `ref: refs/heads/master`；
6. 写入空 `index`。

初始提交立即建立，因此 HEAD 永远指向有效提交，后续命令不需要处理“仓库还没有提交”的情况。

### 4.2 `add`

1. 文件不存在 → `File does not exist.`（优先于 ignore 判断）；
2. 读取当前头提交和暂存区；
3. 若文件被 ignore、未被跟踪、未暂存 → 静默成功，不写对象、不改 index；
4. 读取文件内容写入 Blob；
5. 若内容与当前提交中的版本一致 → 清除该文件的 add 和 remove 标记；
6. 否则记为待添加（同时清除 remove 标记）。

注意 add 保存的是执行 add 时的内容，而不是 commit 时的内容。

### 4.3 `commit`

1. 消息为空 → `Please enter a commit message.`（优先于“没有暂存内容”）；
2. 暂存区为空 → `No changes added to the commit.`；
3. 继承父提交完整快照；
4. 先应用删除标记，再应用添加标记；
5. 写入新 Commit（父提交为当前头，时间为当前 Unix 秒）；
6. 只把**当前分支**前移到新提交，HEAD 不变；
7. 清空 index。

commit 不修改工作目录。

### 4.4 `rm`

| 情况 | 行为 |
|---|---|
| 当前提交跟踪该文件 | 标记删除；工作文件存在时删除 |
| 仅暂存待添加、尚未被跟踪 | 只取消暂存，保留工作文件 |
| 两者都不是 | `No reason to remove the file.` |

### 4.5 `log`

从当前头提交开始，只沿第一个父提交前进，输出到初始提交为止。每条使用 `CommitFormatter::formatEntry`，合并提交会多一行 `Merge: <父1前7位> <父2前7位>`。用 `visited` 集合防止损坏提交图中的环。

### 4.6 `global-log`

1. 从 `Repository::getAllRefCommitIds()` 取得所有本地分支、标签、远程跟踪引用的目标；
2. 用栈做图遍历，沿每个 Commit 的**全部父提交**前进；
3. 用 `std::set` 去重；
4. 按 `timestamp` 降序、同一时间按完整 id 升序排序；
5. 逐条输出。

与 `log` 不同，`global-log` 会进入合并提交的第二个父，并包含标签指向但不在当前分支上的提交；从任何引用都不可达的对象不输出。

### 4.7 `tag`

三种形式：

- `tag`：按名字典序输出 `标签名 完整 commit id`，无标签时无输出；
- `tag <name>`：在**当前头提交**上创建轻量标签；
- `tag <name> <revision>`：解析 revision 后创建。

revision 解析规则（`Repository::tryResolveCommit`）：

1. 与已有标签名完全一致 → 使用该标签的目标提交（即使它也是某个 id 的前缀）；
2. 否则在对象库中按 id 前缀匹配；
3. 只接受 Commit（前缀也可能命中 Blob，必须用 `getType` 排除）；
4. 多个 Commit 匹配时取完整 id 字典序最小者；
5. 都不匹配 → `No commit with that id exists.`。

标签只写 `refs/tags/<name>`，不改变 HEAD、工作目录、暂存区或分支头。

### 4.8 `status`

1. `Repository::listBranchLabels()` 得到本地分支 + 远程跟踪分支，`getCurrentBranch()`
   得到当前分支（用于加 `*`）；
2. 读取当前提交快照与 `StagingArea`；`Staged Files` / `Removed Files` 直接来自
   `additions_` / `removals_`（`map`/`set` 本身有序）；
3. `Modifications`：候选路径取“当前提交 ∪ 暂存待添加 ∪ 暂存待删除”，用 `std::set`
   去重排序后逐个判断：
   - 已暂存待删除 → 跳过（工作文件若重建，归入未跟踪；若确实不存在，删除已暂存）；
   - 暂存待添加 → 与 index 中的 blob id 比；
   - 仅被当前提交跟踪 → 与提交中的 blob id 比；
   - 工作文件不存在 → `(deleted)`，存在但 id 不同 → `(modified)`；
4. `Untracked`：遍历 `WorkingTree::listFiles()`，排除已暂存待添加、被当前提交正常跟踪、
   以及被 `.gitliteignore` 忽略的路径；但“跟踪 → 暂存删除 → 重建”的同名文件例外，
   即使匹配 ignore 也必须显示（README 明确规定）；
5. 由 `StatusReport::render()` 输出；整条命令不写对象、不改 refs/index、不动工作文件。

### 4.9 `branch`

1. 名字格式（首字符、`/`、`\`、非法字符）由 `main.cpp` 统一检查为 `Incorrect operands.`；
2. 同名分支已存在 → `A branch with that name already exists.`；
3. 否则把 `refs/heads/<name>` 设为当前头提交 id（`Repository::setBranchCommitId`）。

只新增一个引用：不切换 HEAD、不改工作目录、不动暂存区。执行前仓库一定在 `master` 上，
因为 `init` 立即建立了指向初始提交的 `master`。

### 4.10 `rm-branch`

1. 分支不存在 → `A branch with that name does not exist.`；
2. 分支就是当前分支 → `Cannot remove the current branch.`（按 README 的顺序检查）；
3. 否则从 refs 中删除 `refs/heads/<name>`（`Repository::removeBranch`）。

只删引用：该分支曾经指向的提交与 Blob 仍留在对象库中，
因此只要还能从别的分支/标签/远程引用到达，`global-log` 仍会输出它们。

### 4.11 `checkout`

三种形式的失败检查顺序严格按 README：

**（1）`checkout -- [filename]`**、**（2）`checkout [revision] -- [filename]`**

1. 第二个形式先解析 revision（标签名优先，再任意长度 id 前缀），失败 →
   `No commit with that id exists.`；
2. 该提交的快照里没有这个文件名 → `File does not exist in that commit.`；
3. 否则用 Blob 内容覆盖这一个工作文件。

两种形式都**不**改 HEAD、分支头、暂存区；因此 `status` 仍能看出“工作文件相对当前提交被改过”。
检查都在写文件之前完成，报错时工作目录不变。

**（3）`checkout [branchname]`**

1. 分支不存在 → `No such branch exists.`
   （注意 `main.cpp` 不校验 checkout 的一个操作数，像 `--` 这样的字符串也走分支解析）；
2. 目标就是当前分支 → `No need to checkout the current branch.`
   （必须在清空暂存区之前退出）；
3. `CheckoutService::hasUntrackedFileInTheWay` 为真 → `There is an untracked file in the way; ...`
   （只读检查，失败时工作目录/HEAD/分支头/暂存区都不变）；
4. 成功：写目标提交跟踪的文件 → 删除当前提交跟踪但目标不跟踪的文件 →
   清空暂存区 → 把 HEAD 指向目标分支。目标分支自己的头指针不移动，各分支头保持独立。

### 4.12 `reset`

1. 解析 revision（标签 / 完整 id / 任意长度前缀），失败 → `No commit with that id exists.`；
2. 未跟踪挡路检查 → `There is an untracked file in the way; ...`；
3. 成功：`CheckoutService::switchToSnapshot` 写目标快照、删除当前提交独有文件 →
   清空暂存区 → 把**当前分支的头**移到目标提交（HEAD 仍指向同一分支，不切换分支）。

`reset` 与 `checkout [branch]` 的区别只有最后一步（移动分支头 vs 改 HEAD），
以及 `reset` 允许目标就是当前提交（此时仍会清空暂存区、重置工作文件）。
未跟踪挡路检查只针对目标快照要写入的路径，因此 reset 到空快照（初始提交）时，
工作目录里其余未跟踪文件不会被删除或报错。

### 4.13 `merge`

```
暂存区非空            → You have uncommitted changes.
分支不存在            → A branch with that name does not exist.
给定分支 == 当前分支  → Cannot merge a branch with itself.
求分割点 split
split == given head   → Given branch is an ancestor of the current branch.（不做未跟踪检查）
split == current head → 快进：未跟踪检查 → 检出 given 完整快照 → 清暂存区
                        → 当前分支指针前移 → 输出 Current branch fast-forwarded.
否则                  → 只读规划 → 未跟踪检查 → 写/删/冲突 → 创建合并提交
                        → 清暂存区 → 有冲突则输出 Encountered a merge conflict.
```

失败检查的顺序就是 README 列出的顺序（暂存区 → 分支存在性 → 自身合并），
前三条都在任何修改之前；祖先关系检查也排在这三条之后。

**快进**复用 `CheckoutService`：未跟踪检查覆盖目标提交的全部路径
（`hasUntrackedFileInTheWay`），随后 `switchToSnapshot` 写出目标快照、
删除当前提交独有文件、清空暂存区，最后只移动当前分支的指针（HEAD 不切换分支）。

**普通合并**：

1. `findSplitPoint` 收集当前头全部祖先（含自身、沿所有父），再从给定头 BFS
   （含自身、父按存储顺序入队），第一个交点是分割点；
2. `planMerge` 对三个快照的路径并集逐路径判断“相对 base 是否修改”，生成
   `result / writes / deletes / conflicts`；
3. `hasUntrackedFileInTheWay` 只检查 `writes + conflicts`——删除路径必然被当前提交
   跟踪，不可能出现未跟踪文件；规则 3（两边都删后工作区重建）和规则 7
   （当前删除、给定未改）不会进入这两个列表，因此不会误报；
4. `apply` 写给定版本、删文件、生成冲突 Blob；命令层用结果快照与
   `[currentId, givenId]` 两个父创建提交，消息为
   `Merged <given> into <current>.`，时间取当前 Unix 秒；
5. 即使没有任何文件变化也必须创建合并提交；冲突内容一并提交，所以合并后
   `status` 是干净的（冲突已进入历史，而不是留在暂存区）。

**冲突文件内容**（`buildConflictContents`）：

```text
<<<<<<< HEAD
<当前分支的文件内容；该分支已删除则为空>
=======
<给定分支的文件内容；该分支已删除则为空>
>>>>>>>
```

每一行都以 `\n` 结束：内容片段若不以 `\n` 结尾（包括只有 `\r` 结尾）会先补一个
`\n`；已删除的一侧不写任何内容，因此不会多出空行；整个文件一定以
`>>>>>>>\n` 结束。

### 4.14 `diff`

三种形式（`diff` / `diff [revision]` / `diff [revision1] [revision2]`）的区别只在
“取哪些快照”：

| 形式 | 旧快照 | 新快照 | 遍历范围 |
|---|---|---|---|
| `diff` | 当前头提交 | 工作目录 | 只遍历旧提交跟踪的文件 |
| `diff [revision]` | 解析出的提交 | 工作目录 | 同上 |
| `diff [rev1] [rev2]` | rev1 的提交 | rev2 的提交 | 两份快照文件名的并集 |

- 暂存区完全忽略；工作目录里新增的未跟踪文件（包括空文件）不参与比较；
- 旧提交跟踪而工作目录中不存在的文件输出为删除（`+++ /dev/null`）；
- revision 支持标签、完整 id、任意长度前缀（复用 `Repository::tryResolveCommit`），
  任一解析失败 → `No commit with that id exists.`；
- 文件按名字典序输出，没有差异时什么都不输出，此外没有任何提示信息。

单文件的 LCS、hunk 与无末尾换行规则见第 2.14 节。

### 4.15 `show`

1. `show` 取当前头提交，`show [revision]` 先按 tag 规则解析（失败 →
   `No commit with that id exists.`）；
2. 先用 `CommitFormatter::formatEntry` 输出 `log` 规定的单条提交格式
   （合并提交包含 `Merge:` 行，条目末尾有空行）；
3. 再输出该提交相对**第一个父提交**的差异：普通提交与唯一父比较，
   合并提交只与第一父比较；没有父提交的初始提交视为与空快照比较；
4. 只读：不修改工作目录、暂存区、分支或标签。

`show` 的 diff 只比较两个提交快照（不看工作目录），因此即使工作区有未提交修改，
输出仍只反映历史。实现上就是 `CommitFormatter::formatEntry` 加
`DiffService::diffSnapshots`，两者之间不再插入额外空行。

---

## 5. 关键算法与边界情况

### 5.1 确定性序列化

- 快照用 `std::map`，消息带长度前缀，字段顺序固定；
- 同样的 Commit 字段永远生成同样的字节和 id；
- 不能直接迭代 `std::unordered_map` 来序列化，否则相同内容可能得到不同 id。

### 5.2 ignore 通配符匹配

`*` 和 `?` 的匹配采用带回溯的经典通配符算法：记录最近一个 `*` 的 token 位置和文件名位置，匹配失败时让该 `*` 多吞一个字符。文件名匹配是“完整匹配”，不是子串匹配。

规则顺序很重要：遍历全部规则，最后一条匹配的规则生效。转义字符在解析阶段被转换成 `LITERAL` token，因此 `literal\*.dat` 只匹配文件名中的字面 `*`。

### 5.3 同秒提交的排序

`global-log` 中大量提交可能在同一秒创建。排序规则严格为：

```cpp
if (left.timestamp != right.timestamp) return left.timestamp > right.timestamp;
return left.getId() < right.getId();
```

这保证输出顺序确定，且满足评测对同时间提交按 id 字典序的要求。

### 5.4 文件与内容边界

- 文件内容允许任意二进制，包括 `\0`、`0xFF`、CRLF；
- 文件名允许空格；序列化 `file <40 位 id> <文件名>` 按固定长度截取 id，剩下整段都是文件名；
- 文件名不允许 `/`、反斜杠、换行（扁平仓库约束；换行会破坏行式序列化）；
- 空文件是合法的 Blob；
- index 行式格式对含换行的文件名不友好，当前项目按 README 的扁平普通文件名使用。

### 5.5 错误顺序

命令层严格按 README 规定的顺序检查，例如：

- `commit`：空消息优先于“没有暂存内容”；
- `add`：文件不存在优先于 ignore；
- `init`：先检查操作数，再检查是否已存在；
- `tag`：先检查同名标签，再解析 revision；
- `checkout [branch]`：不存在 → 当前分支 → 未跟踪挡路；
- `reset`：不存在该提交 → 未跟踪挡路；
- `checkout [revision] -- [file]`：先解析提交，再检查文件是否在该提交中；
- `merge`：已暂存变化 → 分支不存在 → 与自身合并 →（求分割点后）
  祖先关系 → 未跟踪挡路；
- `diff` / `show`：revision 解析失败优先；`diff [rev1] [rev2]` 按参数顺序
  先检查 rev1 再检查 rev2。

所有错误消息以句点结尾，成功命令不输出额外内容。

### 5.6 快照切换为什么覆盖全部目标文件

README 对 `checkout`/`reset` 的措辞是“用目标版本覆盖其跟踪的工作文件”，
没有“内容相同就跳过”的例外；而 `merge` 一节专门要求“当前提交与合并结果相同的路径
不得为了检出完整快照而覆盖”。因此本实现：

- `checkout`/`reset`：写入目标提交跟踪的**所有**文件（内容相同也重写），
  未跟踪挡路检查也覆盖目标快照的所有路径；
- `merge`（快进除外）：只处理三路比较后真正需要改变的路径，无关的未暂存修改
  原样保留，也不会进入合并提交。

因此 `merge` 没有复用 `CheckoutService` 的“整快照写出”（那会覆盖无关修改），
只在**快进**时复用——快进本来就要求“检出给定分支头的完整快照”。
普通合并写工作文件的工作由 `MergeService::apply` 按路径清单完成。

### 5.7 分割点与 criss-cross

- 当前分支的祖先集合用“栈 + `std::set` 去重”收集，**沿每个提交的全部父引用**遍历；
- 从给定分支头做 BFS，同样包含自身，父提交按 `Commit::getParents()` 的存储顺序入队；
- BFS 的层序保证“最近”的公共祖先先被访问，父顺序保证多个候选时的结果确定；
- 这一步必须跟随合并提交的第二个父：`5-merge-05`（合并过 C1 后再合并 B2）和
  `5-merge-07`（criss-cross）都依赖它。`5-merge-07` 中分割点恰好是给定分支的合并父
  `A2` 而不是更早的 `A1`，正是“BFS + 父顺序”的结果。

### 5.8 diff 的确定性细节

- **LCS 并列取舍**：`diff-tie` 用例（旧 `A B A`、新 `A A B`）在某个位置删除旧行与
  添加新行都能得到同样的 LCS 长度。实现按 `dp[i+1][j] >= dp[i][j+1]` 选择删除，
  得到 ` A / -B / A / +B`；若反过来选，会得到另一种同样“合法”的输出。
- **hunk 边界**：变更之间恰好 6 个未修改行仍合并（`diff-gap6`），7 个就拆开
  （多行文件用例：两处修改之间隔 7 行 → 两个 hunk）。
- **空文件**：空内容切分出 0 行，因此“空文件 ↔ 有 N 行”的 hunk 一侧行数为 0，
  起始行写 0；“新增/删除空文件”只有文件头。
- **字节级行语义**：只有 `'\n'` 是行结束符，`'\r'` 只是行内容的一部分。所以
  CRLF 与 LF 一定不同，输出会保留 `'\r'`；文件末尾只有 `'\r'` 时仍要输出
  `\ No newline at end of file`。
- **复杂度**：LCS 是 O(行数²) 时间/空间，gitlite 面向课程规模的文件；
  若要处理超大文件可换成线性空间回溯，但需同时保持并列取舍规则。

---

## 6. 设计取舍

1. **Commit 存完整快照，而不是 tree 对象。**
   gitlite 是扁平仓库，文件数有限；完整 map 实现简单，checkout/status 直接查表。代价是每个提交重复存“文件名 → blob id”的映射，但文件内容仍然共享 Blob。

2. **对象库扁平存储。**
   评测不要求内部布局与 git 相同；扁平目录实现简单、便于整体复制。对象多时可以改为两级目录，接口不变。

3. **引用单文件。**
   避免了含 `/` 的远程跟踪分支名与文件系统的冲突，也便于多引用原子重写。代价是每次修改重写整个 refs 文件，但项目规模很小。

4. **HEAD 用符号引用。**
   HEAD 存 `ref: refs/heads/...`，而不是 commit id。这样 commit 推进当前分支、checkout 只改 HEAD、reset 只改分支头，三种语义自然分离。

5. **暂存区只存 Blob id。**
   内容已经在 `add` 时写入对象库，index 不需要重复存储内容；commit 使用 add 时的内容，而不是提交时工作目录的内容。

6. **对象只追加、不覆盖。**
   同一 id 的文件已存在时直接复用；写入用临时文件 + rename。历史对象无法被悄悄修改，读取时会重新校验哈希。

7. **命令层不直接操作路径和文件。**
   路径知识集中在 `Repository` / `ObjectStore`，命令只调用语义接口，以后改布局不需要改命令。

---

## 7. 测试与验证

### 7.1 单元测试

`tests/ObjectStoreTest.cpp` 覆盖：

- 项目自带 SHA-1 与标准测试向量；
- Blob 文本/二进制/空文件序列化与 `git hash-object` 结果交叉验证；
- Commit 快照、插入顺序无关、初始提交确定性、双父合并提交、损坏拒绝；
- ObjectStore 写入/读取/去重/持久化/篡改检测/路径穿越。

本地结果：`PASS: 68/68 checks passed`。

### 7.2 官方测试

本地（Windows + MinGW 手工编译）运行 `testing/tester.py`，Subtask1～5 与 Bonus-2 结果：

```text
Subtask1（9 个）: 1-init / 1-add-01 / 1-add-02 / 1-add-03 / 1-commit-01 /
                  1-commit-02 / 1-rm / 1-robust            OK
                  1-ignore-add                             FAILED（Windows 文件名限制，见下）
Subtask2（5 个）: 2-log / 2-global-log / 2-tag-01 / 2-tag-02 / 2-robust   OK
Subtask3（15 个）: 3-status-01 … 3-status-10 / 3-branch-01 / 3-branch-02 /
                  3-rm-branch / 3-robust                   OK
                  3-status-11                              OK（单独验证）
Subtask4（15 个）: 4-checkout-01 … 4-checkout-09 / 4-checkout-11 /
                  4-reset-01 / 4-reset-03 / 4-robust       OK
                  4-checkout-10 / 4-reset-02               OK（单独验证）
Subtask5（11 个）: 5-merge-01 / 5-merge-02 / 5-merge-03 / 5-merge-05 /
                  5-merge-06 / 5-merge-07 / 5-merge-08 /
                  5-merge-09 / 5-merge-10 / 5-robust       OK
                  5-merge-04                               OK（单独验证）
Bonus-diff/show（7 个，15 分）:
                  Bonus-diff-01 / 02 / 03 / diff-robust /
                  Bonus-show-01 / 02 / 03                  OK（15/15 分）
```

汇总：65 个 Basic 测试点（Subtask1～5 + Complement）中 59 个直接通过，
1 个因 Windows 文件名限制失败，5 个只是依赖该测试点而被标记 SKIPPED
（其中 4 个已单独验证通过；`Comp-ignore-add` 自身也用到 `literal*.dat`，
只能在 Linux/WSL 下运行）。Bonus-2 的 7 个测试点全部直接通过，得 15/15 分。

三个本地环境问题与 gitlite 逻辑无关：

1. `1-ignore-add` 的失败发生在 tester 的 `+ literal*.dat wug.txt` 拷贝步骤
   （Windows 文件系统不允许 `*` / `?` 出现在文件名中）；依赖它的
   `3-status-11`、`4-checkout-10`、`4-reset-02`、`5-merge-04`、`Comp-ignore-add`
   因此被标记 SKIPPED，把前四个单独运行（改名以绕过依赖图）都能完整通过；
   `Comp-ignore-add` 自己也创建 `literal*.dat`，只能在 Linux/WSL 下运行。
2. `3-robust` 的测试文件是 UTF-8，而 Windows 的 Python 默认用 GBK 读 `.in`，
   会报 `FAILED (gbk)`。设置 `PYTHONUTF8=1` 后通过；Linux/WSL 默认就是 UTF-8。
3. Windows CRT 会把 stdout 的 `'\n'` 翻译成 `"\r\n"`，而本地测试素材是 CRLF，
   这会让 diff 输出多出 `'\r'`。本地构建用一个只在 `build/`（gitignored）里的
   兼容头把 stdout 设为二进制模式，使输出与 Linux 完全一致；工程源码不含该改动。

在 WSL 中的推荐验证方式：

```bash
rm -rf build && cmake -B build && cmake --build build
cd testing
python3 tester.py samples/1-*.in samples/2-*.in samples/3-*.in \
                     samples/4-*.in samples/5-*.in samples/Comp-*.in \
                     samples/Bonus-diff-*.in samples/Bonus-show-*.in
```

---

## 8. 后续扩展

尚未实现的命令可以沿用现有分层：

| 命令 | 复用/新增 |
|---|---|
| 远程 | 新增 RemoteStore/对象复制；`refs/remotes/...` 已预留命名空间，`status` 已能显示，`checkout` 需扩展为接受远程跟踪分支 |
| `pull` | fetch 成功后复用 `MergeService`（与 `merge` 完全同一套三路比较） |

需要保持的关键不变量：

1. HEAD 指向的分支和提交必须存在；
2. 当前分支不能被删除；
3. 引用中的 id 必须是 40 位十六进制；
4. index 中同一文件不能同时有 add 和 remove；
5. commit/checkout/reset/merge 成功后 index 必须清空；
6. 所有引用/index 写入要整体一致；
7. 所有序列化必须确定性；
8. 命令层负责输出，仓库层不打印、不退出。
