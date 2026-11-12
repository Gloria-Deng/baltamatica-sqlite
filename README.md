# baltamatica-sqlite

> 面向科学计算的轻量级 SQLite 数据库插件 —— 为**北太天元（Baltamatica）**提供一套 MATLAB 风格的数据库读写接口。

[特性](#特性) · [接口](#接口) · [构建](#构建) · [快速上手](#快速上手) · [示例](#示例) · [测试](#测试) · [目录结构](#目录结构) · [许可证](#许可证)

## 这是什么

`baltamatica-sqlite` 是北太天元的一个原生插件（动态库），把 SQLite 接入北太天元的脚本环境。它以 C11 实现了一个平台无关的数据引擎层（`db_core`），再通过 BEX API 暴露为 17 个用户函数，让科学计算里的「结果落库、SQL 聚合、参数扫描归档、真实数据入库」不再需要 CSV / MAT 中转。

### 特性

- **完整的关系接口**：连接管理、SQL 查询/执行、整表读写、嵌套事务、导入选项。
- **MATLAB 风格返回**：查询返回 `table`，`fetch` / `sqlread` 还带 `Rows / Truncated / IsEmpty` 诊断输出；日期列可自动落成内核 `datetime`。
- **线程安全**：同一连接上的每次调用原子化（可重入操作锁）；并发扩展的正确用法是每线程一个连接，或把多步操作包进同一事务接口。
- **类型健壮**：INT64 精度上界、BLOB / TEXT / LOGICAL / DATETIME 归一化、BLOB→string 转换、列别名统一。
- **可脱离宿主测试**：引擎层用纯 C 的 `core_test` 单独编译运行，不依赖北太天元主程序。
- **真实数据可复现**：示例使用 NOAA GHCN-Daily 武汉 2019 逐日气象观测，附逐字节取数凭据（`data/SOURCE.md`）。

## 接口

插件共注册 19 条接口：17 个用户接口 + 2 个诊断接口。

| 函数 | 作用 |
|---|---|
| `sqlite(dbfile[, mode, ...])` | 打开 / 创建数据库，返回连接对象 |
| `close(conn)` / `isopen(conn)` | 关闭连接 / 查询连接是否有效 |
| `fetch(conn, sql)` | 执行 SELECT，返回 `table` |
| `execute(conn, sql)` | 执行非查询语句（DDL / DML） |
| `sqlread(conn, table)` | 读取整张表 |
| `sqlwrite(conn, table, data)` | 把 `table` / `struct` 写入数据库 |
| `begin` / `savepoint` / `release` / `commit` / `rollback` | 嵌套事务控制 |
| `databaseImportOptions(conn, src)` | 生成数据导入选项对象 |
| `sqltables(conn)` / `sqlcolumns(conn, t)` | 列出表 / 列信息 |
| `sqliteversion()` | 返回 SQLite 库版本 |
| `lasterror(conn)` | 最近一次失败的错误码与信息 |
| `openconnections()` | 当前存活连接数（泄漏自检） |
| `own_probe` | 内部容器所有权自检 |

连接 `mode`：`readwrite`（默认）、`readonly`、`create`、`new`、`memory`，另有 `ro / rw / mem / temp / exclusive` 等常用别名。

连接选项：`BusyTimeout`、`Timeout`、`JournalMode`、`ForeignKeys`、`Synchronous`、`CacheSize`、`CaseSensitiveLike`、`StmtCache`。

## 构建

### 依赖

- 北太天元 SDK：安装目录需含 `include/bex/bex.h` 与 `lib/libbex.lib`（Windows）/ `libbex.so`（Linux），要求 Baltamatica ≥ 4.1。
- C 编译器：gcc / clang / zig cc（可用 `CC` 覆盖）。
- 可选：CMake ≥ 3.16。

### build.sh（推荐）

```bash
# 自动探测编译器与北太天元安装目录
sh build/build.sh

# 显式指定安装目录 / 编译器
BALTAM_ROOT="/c/Program Files/baltamatica" sh build/build.sh
CC=clang sh build/build.sh
```

产物：`build/main.dll`（Linux 为 `main.so`）、`build/core_test(.exe)`，并同步到 `dist/sqlite/`。

### CMake

```bash
cmake -B build-cmake -DBALTAM_ROOT=/path/to/baltamatica
cmake --build build-cmake
```

两个入口产出同一种产物：同一组宏、同一档告警旗标、同一份导出收口（`build/exports.map`）。

### 安装

把 `dist/sqlite/`（`main.dll` + `config.json`）作为插件目录放入北太天元的插件路径，然后在脚本里：

```matlab
load_plugin('sqlite');
```

## 快速上手

```matlab
load_plugin('sqlite');

db = sqlite('science.db', 'create');          % 建库
execute(db, 'CREATE TABLE run (id INTEGER, T REAL, err REAL)');

data = table((1:100)', rand(100,1), rand(100,1)*1e-3, ...
             'VariableNames', {'id','T','err'});
sqlwrite(db, 'run', data);                    % 整表写入

r = fetch(db, 'SELECT AVG(T) AS m, MAX(err) AS e FROM run');
fprintf('mean T = %.6f, max err = %.3e\n', r.m, r.e);

begin(db);
execute(db, 'INSERT INTO run VALUES (101, 3.14, 0.0)');
rollback(db);                                 % 回滚后 101 行不生效

close(db);
```

## 示例

`examples/` 里是可复跑的科学计算端到端脚本（每个都以 `*_OK` 结尾判定）：

- `heat_db_case.m` —— 瞬态热传导仿真 → 落库 → SQL 聚合 / 筛选 → 取回出图。
- `sweep_archive_case.m` —— 求解器参数扫描结果的落库、聚合与拟合。
- `realdata_case.m` —— 真实观测数据（GHCN 武汉 2019）落库 + SQL 侧问答 + 内存 / SQL 交叉核对。
- `perf_compare_case.m` —— SQLite 插件 vs CSV 中转，10 万行同源数据三档对照。
- `native_baseline_case.m` —— 北太天元原生 `save` / `load` 持久化做同样四段的基线对照。

## 测试

- 引擎层（无需宿主）：

```bash
sh build/build.sh
./build/core_test
```

- 宿主层（需北太天元）：

```matlab
load_plugin('sqlite');
run('tests/plugin_test.m');
```

- 静态检查：`sh build/check_static.sh`（cppcheck、gcc `-fanalyzer`、`-Wformat-truncation` 等）。

## 目录结构

```
.
├── src/                 # db_core（平台无关引擎层）+ sqlite_plugin（BEX 入口）
├── third_party/sqlite/  # SQLite amalgamation（public domain）
├── examples/            # 5 个端到端科学计算场景
├── tests/               # core_test.c（引擎层）+ plugin_test.m 等（宿主层）
├── build/               # build.sh / CMake 配套脚本 / exports.map
├── dist/sqlite/         # 打包后的插件目录（config.json + 构建出的动态库）
├── data/                # GHCN 武汉 2019 数据 + 取数凭据 SOURCE.md
├── CMakeLists.txt
└── config.json          # 插件清单
```

## 数据说明

示例用到的 `data/ghcn_wuhan_2019.csv` 来自 NOAA NCEI 的 GHCN-Daily（武汉台站 `CHM00057494`，2019 逐日），是真实观测值；取数 URL、字节数、SHA-256 与缺失值统计见 `data/SOURCE.md`，并已按来源要求引用署名。

## 许可证

插件自身代码（`src/`、`tests/`、`build/`、`examples/`）采用 MIT License；内置 SQLite amalgamation 属 public domain（见 `third_party/sqlite/VENDOR_MANIFEST.txt`）。详见 [LICENSE](LICENSE)。
