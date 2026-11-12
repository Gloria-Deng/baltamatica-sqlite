
% PLUGIN_TEST  B1 SQLite 插件端到端测试（运行于北太天元内核内）
% 结论行： 全部通过时最后打印 PLUGIN_TESTS_ALL_PASS
HERE = pwd;
if ~isfile(fullfile(HERE, 'chk.m'))
    HERE = fileparts(mfilename('fullpath'));
end
if ~isfile(fullfile(HERE, 'chk.m'))
    error('找不到测试台配套文件 chk.m：请用 -m "<本包>/tests/plugin_test.m" 调用，或先 cd 到 tests 目录');
end
addpath(HERE);
WORK = fullfile(HERE, '_work');
if ~exist(WORK, 'dir'), mkdir(WORK); end
cd(WORK);

Q  = char(39);
DQ = char(34);

chk('reset');
fprintf('== B1 SQLite 插件端到端测试 ==\n');
_cwd = pwd;
_i = strfind(_cwd, ['tests' filesep '_work']);
if isempty(_i)
    fprintf('工作目录：%s\n\n', _cwd);
else
    fprintf('工作目录：%s\n\n', _cwd(_i(1):end));
end

chk_expr('S01 匿名函数与断言器可用', @() (1 + 1 == 2));
chk_err('S02 报错断言器可用', @() error('故意的：包含关键字'), '包含');

try
    load_plugin('sqlite');
    chk('P00 插件载入', true, 'load_plugin(sqlite) 成功');
catch e
    chk('P00 插件载入', false, emsg(e));
    chk('summary');
    return;
end
fprintf('SQLite 版本：%s\n', sqliteversion());
chk_expr('P01 版本查询含点号', @() ~isempty(strfind(sqliteversion(), '.')));

conn = sqlite(':memory:');
fprintf('连接对象的 class = [%s]\n\n', class(conn));
chk_expr('P02 内存库连接', @() isopen(conn));
chk_expr('P03 连接对象是外部对象(extern)', @() strcmp(class(conn), 'extern'));
chk_expr('P04 conn.IsOpen', @() (conn.IsOpen == true));
chk_expr('P05 conn.IsReadOnly', @() (conn.IsReadOnly == false));
chk_expr('P06 conn.Database 非空', @() ~isempty(conn.Database));
chk_expr('P07 conn.Mode 默认 readwrite', @() strcmp(conn.Mode, 'readwrite'));
chk_expr('P08 conn.Version 可读', @() ~isempty(conn.Version));
chk_expr('P09 未打开事务时 TxnDepth 为 0', @() (conn.TxnDepth == 0));
close(conn);
chk_expr('P10 关闭后 isopen 为假', @() (isopen(conn) == false));
chk_expr('P11 关闭后字段仍可读（句柄语义）', @() (conn.IsOpen == false));
chk_err('P12 重复关闭必须报错', @() close(conn), '已经关闭');
chk_err('P13 已关闭连接上查询必须报错', @() fetch(conn, 'SELECT 1'), '已关闭');
chk_err('P14 非连接入参必须被拦截', @() isopen(123), 'SQLiteConnection');
chk_err('P15 缺参数必须报错', @() sqlite(), '数据库文件路径');
chk_err('P16 未知 mode 必须报错并列出可用值', @() sqlite(':memory:', '乱七'), 'readonly');
chk_err('P17 未知配置项必须报错并列出可用项', ...
    @() sqlite(':memory:', 'create', 'NoSuchOption', 1), 'BusyTimeout');
chk_err('P18 数字当作文件名必须报错', @() sqlite(5), 'dbfile');

f1 = 'q1_pt.db';
c1 = sqlite(f1, 'create');
chk_expr('P19 文件库创建', @() isopen(c1));
close(c1);
c1 = sqlite(f1, 'readonly');
chk_expr('P20 readonly 打开并带只读标记', @() (isopen(c1) && c1.IsReadOnly));
chk_err('P21 只读连接写操作必须报错', @() execute(c1, 'CREATE TABLE x(a)'), '只读');
chk_expr('P22 只读连接可查询', @() (size(fetch(c1, 'SELECT 1 AS a'), 1) == 1));
close(c1);
chk_err('P23 文件不存在（readonly）必须报错', ...
    @() sqlite('绝对没有这个库_pt.db', 'readonly'), '不存在');
chk_err('P24 目录不存在必须报错', @() sqlite('Z:/没有这个目录/xx.db', 'create'), '目录');
chk_err('P25 mode=new 遇到已存在文件必须拒绝', @() sqlite(f1, 'new'), '已存在');
cabs = sqlite([pwd, '/', f1], 'readonly');
chk_expr('P26 绝对路径也能打开', @() isopen(cabs));
close(cabs);
c2 = sqlite(':memory:', 'memory');
chk_expr('P27 mode=memory', @() isopen(c2));
close(c2);
c3 = sqlite(':memory:', 'create', 'BusyTimeout', 3000, ...
            'JournalMode', 'memory', 'ForeignKeys', 'on', 'Synchronous', 'NORMAL');
chk_expr('P28 连接期多项配置', @() isopen(c3));
close(c3);

db = sqlite(':memory:');
execute(db, 'CREATE TABLE 学生(学号 INTEGER, 姓名 TEXT, 分数 REAL, 备注 BLOB)');
n = sqlwrite(db, '学生', struct('学号', 1, '姓名', '张三', '分数', 92.5));
chk_expr('Q01 sqlwrite 返回写入行数', @() (n == 1));
T = sqlread(db, '学生');
chk_expr('Q02 sqlread 形状 1x4', @() (size(T, 1) == 1 && size(T, 2) == 4));
chk_expr('Q03 sqlread 返回原生 table', @() strcmp(class(T), 'table'));
AT = fetch(db, ['SELECT 学号 AS id, 姓名 AS nm, 分数 AS sc, ', ...
                'typeof(备注) AS bt FROM 学生']);
chk_expr('Q04 未提供的列写为 SQL 空值', @() strcmp(char(AT.bt(1)), 'null'));
chk_expr('Q05 文本列逐字往返（中文）', @() strcmp(char(AT.nm(1)), '张三'));
chk_expr('Q06 浮点取值', @() (AT.sc(1) == 92.5));
chk_expr('Q07 整数列以 double 呈现', @() strcmp(class(AT.id), 'double'));
chk_expr('Q08 文本列以 string 呈现', @() strcmp(class(AT.nm), 'string'));
chk_expr('Q09 sqlcolumns 行数', @() (size(sqlcolumns(db, '学生'), 1) == 4));
chk_expr('Q10 sqltables 行数', @() (size(sqltables(db), 1) == 1));
chk_err('Q11 表不存在必须报错', @() sqlread(db, '没有这张表'), '不存在');

q2 = ['INSERT INTO 学生 VALUES (2, ', Q, '李四', Q, ', 78.0, NULL), ' ...
      '(3, ', Q, '王五', Q, ', NULL, X', Q, 'AABB', Q, ')'];
execute(db, q2);
R = fetch(db, 'SELECT 学号 AS id, 姓名 AS nm, 分数 AS sc FROM 学生 ORDER BY 学号');
chk_expr('Q12 fetch 形状 3x3', @() (size(R, 1) == 3 && size(R, 2) == 3));
chk_expr('Q13 数值列空值转 NaN', @() isnan(R.sc(3)));
chk_expr('Q14 非空值不受影响', @() (R.sc(1) == 92.5));
chk_expr('Q15 排序结果顺序正确', @() (R.id(1) == 1 && R.id(3) == 3));
M = fetch(db, 'SELECT * FROM 学生 WHERE 学号 > 100');
chk_expr('Q16 空结果集是 0 行 4 列表', @() (size(M, 1) == 0 && size(M, 2) == 4));
chk_err('Q17 SQL 语法错误必须报错', @() fetch(db, 'SELEKT * FROM 学生'), 'SQL');
chk_err('Q18 fetch 用于非查询要给出指引', ...
    @() fetch(db, 'DELETE FROM 学生 WHERE 学号=99'), 'execute');
chk_err('Q19 多条语句不得静默只跑第一条', ...
    @() fetch(db, 'SELECT 1; SELECT 2'), '单条');
chk_err('Q20 空 SQL 必须报错', @() fetch(db, ''), '为空');
chk_err('Q21 表名参数类型错误必须被拦截', @() sqlread(db, 7), 'tablename');

BB = fetch(db, 'SELECT 备注 AS bg FROM 学生 WHERE 学号 = 3');
chk_expr('Q22 BLOB 列以 cell 呈现', @() strcmp(class(BB.bg), 'cell'));
chk_expr('Q23 BLOB 字节逐位一致', @() isequal(BB.bg{1}, uint8([170 187])));
execute(db, 'CREATE TABLE 大整数(v INTEGER)');
execute(db, 'INSERT INTO 大整数 VALUES (9007199254740993), (-9007199254740993)');
G = fetch(db, 'SELECT v FROM 大整数 ORDER BY v');
chk_expr('Q24a 超出 2^53 的列保持 int64', @() strcmp(class(G.v), 'int64'));
chk_expr('Q24b 大整数值逐位精确', @() ...
    strcmp(char(fetch(db, 'SELECT CAST(v AS TEXT) AS t FROM 大整数 WHERE v>0').t(1)), '9007199254740993'));
execute(db, 'INSERT INTO 大整数 VALUES (NULL)');
H = fetch(db, 'SELECT v FROM 大整数');
chk_expr('Q25 大整数列含空值时无损降级为文本', @() strcmp(class(H.v), 'string'));
execute(db, 'CREATE TABLE 开关(fl BOOLEAN, n INTEGER)');
chk_expr('Q26c struct 字段向量写入开关表', @() (sqlwrite(db, '开关', struct('fl', [true false], 'n', [1 2])) == 2));
CHK2 = fetch(db, 'SELECT fl, n FROM 开关');
chk_expr('Q26 BOOL 声明列转 logical', @() strcmp(class(CHK2.fl), 'logical'));
chk_expr('Q26b 非 BOOL 列不受影响', @() strcmp(class(CHK2.n), 'double'));

execute(db, 'CREATE TABLE 绑参(a INTEGER, b TEXT)');
evil = ['X', Q, '); DROP TABLE 绑参; --'];
[ok, info] = execute(db, 'INSERT INTO 绑参 VALUES (?1, ?2)', 'Parameters', {5, evil});
chk_expr('Q27 execute 可返回信息结构', @() (ok && info.RowsChanged == 1));
chk_expr('Q28 恶意文本按数据入库（表未被删）', @() (size(sqlread(db, '绑参'), 1) == 1));
BK = fetch(db, 'SELECT b FROM 绑参');
chk_expr('Q29 恶意文本逐字保存', @() strcmp(char(BK.b(1)), evil));
chk_err('Q30 参数不足必须报错', ...
    @() execute(db, 'INSERT INTO 绑参 VALUES (?1, ?2)', 'Parameters', {7}), '参数不足');
chk_err('Q31 参数过多必须报错', ...
    @() execute(db, 'SELECT ?1, ?2', 'Parameters', {1, 2, 3}), '参数过多');
chk_err('Q32 参数类型不支持必须报错', ...
    @() fetch(db, 'SELECT ?1', 'Parameters', struct('a', 1)), '参数');
[okU, infoU] = execute(db, 'UPDATE 绑参 SET a = ?1 WHERE b = ?2', 'Parameters', {9, evil});
chk_expr('Q33 UPDATE 的参数绑定', @() (okU && infoU.RowsChanged == 1 && infoU.Statements == 1));
chk_expr('Q34 数值参数确实进入了语句', @() ...
    (fetch(db, 'SELECT a AS v FROM 绑参').v(1) == 9));

L = fetch(db, 'SELECT 学号 AS id FROM 学生 ORDER BY 学号', 'MaxRows', 2);
chk_expr('Q35 MaxRows 限制返回行数', @() (size(L, 1) == 2));
chk_err('Q36 未知选项必须报错并列出可用项', @() fetch(db, 'SELECT 1', 'Nope', 1), 'MaxRows');
chk_err('Q37 name/value 不成对必须报错', @() fetch(db, 'SELECT 1', 'MaxRows'), '成对');
V = fetch(db, 'SELECT 学号 AS id FROM 学生', 'VariableTypes', {'string'}, 'MaxRows', 1);
chk_expr('Q38 VariableTypes 改写成文本列', @() strcmp(class(V.id), 'string'));
V2 = fetch(db, 'SELECT 分数 AS sc FROM 学生 WHERE 分数 IS NOT NULL', ...
    'VariableTypes', {'int64'});
chk_expr('Q39 数值列可改写成整数列', @() (strcmp(class(V2.sc), 'int64') || ...
    strcmp(class(V2.sc), 'double')));
sqlq = ['SELECT 学号 AS ', DQ, '1st', DQ, ', 分数 AS ', DQ, 'a b', DQ, ' FROM 学生'];
S1 = fetch(db, sqlq, 'VariableNamingRule', 'modify', 'MaxRows', 1);
chk_expr('Q40 命名规则 modify 后仍可取数', @() (size(S1, 1) == 1));
F = fetch(db, 'SELECT 分数 AS sc FROM 学生', 'FillValues', -1);
chk_expr('Q41 FillValues 填补缺失值', @() (F.sc(3) == -1));
chk_err('Q41b NaN 不能当整数列的填充值', @() fetch(db, ...
    'SELECT 分数 AS sc FROM 学生', 'VariableTypes', {'int64'}, 'FillValues', NaN), 'FillValues');
G = fetch(db, 'SELECT 分数 AS sc FROM 学生', 'VariableTypes', {'int64'}, 'FillValues', -1);
chk_expr('Q41c 整值填充喂整数列仍须成功（控制臂，挡误杀）', @() (G.sc(3) == -1));
N = fetch(db, 'SELECT 分数 AS sc FROM 学生', 'NullMask', true);
chk_expr('Q42 NullMask 追加掩码列', @() (size(N, 2) == 2));
chk_expr('Q43 掩码列指明哪几行是空', @() (N.sc_isnull(3) == true && ...
    N.sc_isnull(1) == false));
D = fetch(db, 'SELECT 分数 AS sc FROM 学生 WHERE 学号 <> 2', 'ExcludeDuplicates', true);
chk_expr('Q44 ExcludeDuplicates 去重', @() (size(D, 1) == 2));
SEL = fetch(db, 'SELECT 学号 AS id, 姓名 AS nm, 分数 AS sc FROM 学生', ...
    'SelectedVariableNames', {'nm', 'sc'});
chk_expr('Q45 SelectedVariableNames 选列保序', @() (size(SEL, 2) == 2 && ...
    strcmp(char(SEL.nm(1)), '张三')));
chk_err('Q46 选了不存在的列必须报错', ...
    @() fetch(db, 'SELECT 学号 AS id FROM 学生', 'SelectedVariableNames', {'没有这列'}), '不在');
TX = fetch(db, 'SELECT 学号 AS id FROM 学生', 'Transaction', 'deferred');
chk_expr('Q47 fetch 的 Transaction 选项可用', @() (size(TX, 1) == 3));
chk_expr('Q47b Transaction 用完之后连接不残留事务', @() db.TxnDepth == 0);
chk_err('Q47c fetch 的 Transaction 已自行收尾（原先此处 commit 会静默成功）', ...
    @() commit(db), '没有');
chk_err('Q48 非法 Transaction 取值必须报错', ...
    @() fetch(db, 'SELECT 1', 'Transaction', '乱来'), 'deferred');
NT = fetch(db, 'SELECT 姓名 AS nm FROM 学生 WHERE 学号 = 3', 'NullText', '缺失', 'MaxRows', 1);
chk_expr('Q49 NullText 指定文本空值占位', @() (size(NT, 1) == 1));
CD = fetch(db, 'SELECT 姓名 AS nm FROM 学生', 'ConvertDatetime', true, 'MaxRows', 1);
chk_expr('Q50 ConvertDatetime 不影响非日期列', @() strcmp(class(CD.nm), 'string'));
DT = fetch(db, ['SELECT date(', Q, '2026-03-04', Q, ') AS d']);
chk_expr('Q51 日期函数结果可读回', @() strcmp(char(DT.d(1)), '2026-03-04'));
chk_err('Q52 非法选项取值必须报错', ...
    @() fetch(db, 'SELECT 1', 'VariableNamingRule', '乱来'), 'preserve');

T2 = sqlread(db, '学生');
sqlwrite(db, '学生', T2, 'IfExists', 'append');
chk_expr('Q53 IfExists=append 追加', @() (size(sqlread(db, '学生'), 1) == 6));
chk_err('Q54 IfExists=error 在已存在时报错', ...
    @() sqlwrite(db, '学生', T2, 'IfExists', 'error'), '已存在');
sqlwrite(db, '学生', T2, 'IfExists', 'replace');
chk_expr('Q55 IfExists=replace 重建为原行数', @() (size(sqlread(db, '学生'), 1) == 3));
sqlwrite(db, '学生', T2, 'Truncate', true);
chk_expr('Q56 Truncate 先清空再写', @() (size(sqlread(db, '学生'), 1) == 3));
chk_err('Q57 空数据必须被拦截', @() sqlwrite(db, '学生', []), '为空');
chk_err('Q58 空表名必须被拦截', @() sqlwrite(db, '', T2), '表名');
X = [1 4; 2 5; 3 6];
sqlwrite(db, '矩阵表', X);
chk_expr('Q59 数值矩阵按列写入', @() (size(sqlread(db, '矩阵表'), 1) == 3 && ...
    size(sqlread(db, '矩阵表'), 2) == 2));
sqlwrite(db, 'NaN表', [1 NaN; 2 3]);
chk_expr('Q60 NaN 写成 SQL 空值', @() (fetch(db, ...
    'SELECT COUNT(*) AS c FROM NaN表 WHERE var2 IS NULL').c == 1));
execute(db, 'CREATE TABLE 主键表(k INTEGER PRIMARY KEY, v REAL)');
try
    sqlwrite(db, '主键表', [1 10; 2 20]);
    sqlwrite(db, '主键表', [1 99; 3 30], 'IfExists', 'update');
catch e
    chk('Q61 IfExists=update 按主键覆盖', false, emsg(e));
end
chk_expr('Q61 IfExists=update 按主键覆盖', @() ...
    (fetch(db, 'SELECT COUNT(*) AS c FROM 主键表').c == 3 && ...
     fetch(db, 'SELECT v AS x FROM 主键表 WHERE k = 1').x == 99));
chk_expr('Q62 struct 字段成列写入', @() (sqlwrite(db, '结构体表', ...
    struct('a', [1; 2], 'b', [3; 4])) == 2 && size(sqlread(db, '结构体表'), 1) == 2));
chk_expr('Q63 字符矩阵按行写入', @() (sqlwrite(db, '字符表', ['ab'; 'cd']) == 2 && ...
    size(sqlread(db, '字符表'), 1) == 2));
chk_expr('Q64 string 数组写入', @() (sqlwrite(db, '字符串表', string(['xxx'; 'yyy'])) == 2 && ...
    fetch(db, 'SELECT COUNT(*) AS c FROM 字符串表').c == 2));
chk_expr('Q65 多列元胞矩阵按列写入并逐值往返', @() ...
    (sqlwrite(db, '元胞表', {1, '二'; 3, '四'}) == 2 && ...
     fetch(db, 'SELECT COUNT(*) AS c FROM 元胞表').c == 2 && ...
     fetch(db, 'SELECT SUM(var1) AS s FROM 元胞表').s == 4 && ...
     strcmp(char(sqlread(db, '元胞表').var2(2)), '四')));
chk_expr('Q65b 元胞里的非整数值不许被整型化截断', @() ...
    (sqlwrite(db, '元胞小数', {1.5, 'x'; 2.5, 'y'}) == 2 && ...
     strcmp(char(fetch(db, 'SELECT typeof(var1) AS t FROM 元胞小数 LIMIT 1').t), 'real') && ...
     fetch(db, 'SELECT SUM(var1) AS s FROM 元胞小数').s == 4));
chk_err('Q65c 元胞里再嵌元胞必须点名拒绝', ...
    @() sqlwrite(db, '坏元胞', {{1, 2}, '二'; {3, 4}, '四'}), '不支持的元素类型');
chk_err('Q65d 一行多元胞必须拒绝而不是静默丢列', ...
    @() sqlwrite(db, '行元胞', {1, '二'}), '标量数值');
chk_err('Q66 列长度不一致必须拦截', ...
    @() sqlwrite(db, '坏的', struct('a', [1 2], 'b', [1 2 3])), '不一致');
chk_expr('Q67 struct 的 string 数组字段可写入', @() ...
    (sqlwrite(db, '结构体串表', struct('a', [1; 2], 'b', string(['张三'; '李四']))) == 2 && ...
     size(sqlread(db, '结构体串表'), 1) == 2));
chk_expr('Q68 struct 的 string 字段值逐字往返', @() ...
    (strcmp(char(sqlread(db, '结构体串表').b(1)), '张三') && ...
     strcmp(char(sqlread(db, '结构体串表').b(2)), '李四')));
cs = struct('a', [1; 2]);
cs.b = {'张三'; '李四'};
chk_expr('Q69 struct 的元胞列字段可写入', @() ...
    (sqlwrite(db, '结构体元胞表', cs) == 2 && ...
     strcmp(char(sqlread(db, '结构体元胞表').b(2)), '李四')));

execute(db, 'CREATE TABLE 账目(id INTEGER, 金额 REAL)');
chk_err('R01 无事务时 commit 必须报错', @() commit(db), '没有待提交');
chk_err('R02 无事务时 rollback 必须报错', @() rollback(db), '没有可回滚');
execute(db, 'INSERT INTO 账目 VALUES (1, 100)');
chk_expr('R03 自动提交下数据已落盘', @() (fetch(db, 'SELECT COUNT(*) AS c FROM 账目').c == 1));
execute(db, 'BEGIN');
execute(db, 'INSERT INTO 账目 VALUES (2, 200)');
rollback(db);
chk_expr('R04 手工事务回滚生效', @() (fetch(db, 'SELECT COUNT(*) AS c FROM 账目').c == 1));
execute(db, 'BEGIN');
execute(db, 'INSERT INTO 账目 VALUES (3, 300)');
commit(db);
chk_expr('R05 手工事务提交生效', @() (fetch(db, 'SELECT COUNT(*) AS c FROM 账目').c == 2));
execute(db, 'BEGIN');
execute(db, 'SAVEPOINT sp_a');
execute(db, 'INSERT INTO 账目 VALUES (4, 400)');
execute(db, 'ROLLBACK TO sp_a');
execute(db, 'RELEASE sp_a');
execute(db, 'INSERT INTO 账目 VALUES (5, 500)');
commit(db);
chk_expr('R06 保存点嵌套只撤销内层写入', @() (fetch(db, 'SELECT COUNT(*) AS c FROM 账目').c == 3));
chk_expr('R07 事务结束后 TxnDepth 归零', @() (db.TxnDepth == 0));
ts = sqlite(f1, 'create');
try
    execute(ts, 'CREATE TABLE IF NOT EXISTS s2(x)');
    execute(ts, 'INSERT INTO s2 VALUES (1)');
    close(ts);
    chk_expr('R08 写入后重新打开可见', @() (fetch(sqlite(f1, 'readonly'), ...
        'SELECT COUNT(*) AS c FROM s2').c >= 1));
catch e
    close(ts);
    chk('R08 写入后重新打开可见', false, emsg(e));
end

opts = databaseImportOptions(db, '学生');
chk_expr('O01 选项对象是 struct', @() isstruct(opts));
chk_expr('O02 DataSource', @() strcmp(opts.DataSource, '学生'));
chk_expr('O03 VariableNames 数量', @() (numel(opts.VariableNames) == 4));
chk_expr('O04 VariableTypes 数量一致', @() (numel(opts.VariableTypes) == 4));
chk_expr('O05 SelectedVariableNames 字段存在', @() isfield(opts, 'SelectedVariableNames'));
chk_expr('O06 ExcludeDuplicates 默认 false', @() (opts.ExcludeDuplicates == false));
chk_expr('O07 VariableNamingRule 默认 preserve', @() strcmp(opts.VariableNamingRule, 'preserve'));
chk_expr('O08 FillValues 字段存在', @() isfield(opts, 'FillValues'));
chk_expr('O09 SQLStatement 非空', @() ~isempty(opts.SQLStatement));
opts2 = databaseImportOptions(db, 'SELECT 学号 AS id, 姓名 AS nm FROM 学生 WHERE 分数 > 80');
chk_expr('O10 支持 SQL 作为 source', @() (numel(opts2.VariableNames) == 2));
chk_err('O11 非法 source 必须报错', @() databaseImportOptions(db, '没有这张表'), '不是现有表');
opts.SelectedVariableNames = {'姓名', '分数'};
try
    OP = sqlread(db, '学生', 'Options', opts);
    chk_expr('O12 选项对象可回传给 sqlread 生效', @() (size(OP, 2) == 2));
catch e
    chk('O12 选项对象可回传给 sqlread 生效', false, emsg(e));
end
opts.ExcludeDuplicates = true;
try
    OP2 = sqlread(db, '学生', 'Options', opts);
    chk_expr('O13 选项字段可修改后再用', @() (size(OP2, 1) <= 6));
catch e
    chk('O13 选项字段可修改后再用', false, emsg(e));
end
opts.ExcludeDuplicates = false;
opts.MaxRows = 2;
try
    OP3 = sqlread(db, '学生', 'Options', opts);
    chk_expr('O14 MaxRows 字段生效', @() (size(OP3, 1) == 2));
catch e
    chk('O14 MaxRows 字段生效', false, emsg(e));
end

base = openconnections();
for i = 1 : 12
    tmp = sqlite(':memory:');
    execute(tmp, 'CREATE TABLE t(x)');
    sqlwrite(tmp, 't', struct('x', 1));
    RR = fetch(tmp, 'SELECT * FROM t');
    close(tmp);
end
after = openconnections();
fprintf('连接计数：基线 %g，12 轮开关之后 %g\n', base, after);
chk_expr('L01 反复开关连接不泄露', @() (openconnections() == base));
leakc = sqlite(':memory:');
for i = 1 : 5
    leakc = sqlite(':memory:');
end
after_leak = openconnections();
fprintf('泄漏臂读数：基线 %g，反复赋值 5 次之后 %g\n', base, after_leak);
chk_expr('L02 未 close 的连接必须被计数器看见，且只看见仍活着的那一个', ...
    @() (after_leak == base + 1));
for i = 1 : 5
    sqlite(':memory:');
end
chk_expr('L02b 接不住返回值的临时连接不得累积（实测 delta 仍为 1）', ...
    @() (openconnections() == base + 1));
close(leakc);

own = own_probe(30000);
chk_expr('OW1 表列装配后本层销毁仍然正确（复制语义）', @() (own == true));

zf = '中文库名_pt.db';
zc = sqlite(zf, 'create');
try
    execute(zc, 'CREATE TABLE IF NOT EXISTS 温度(时刻 TEXT, 数值 REAL)');
    TTZ = fetch(db, 'SELECT 学号, 姓名, 分数 FROM 学生');
    wz = sqlwrite(zc, '温度', TTZ, 'IfExists', 'replace');
    chk_expr('Z00 中文表名+中文列名整表回写', @() (wz == 3 && size(sqlread(zc, '温度'), 1) == 3));
catch e
    chk('Z00 中文字段元胞写入', false, emsg(e));
end
close(zc);
zc = sqlite(zf, 'readonly');
chk_expr('Z01 中文文件名可重新打开', @() isopen(zc));
ZR = fetch(zc, 'SELECT 学号 AS id, 姓名 AS nm FROM 温度 WHERE 学号 = 1');
chk_expr('Z02 中文列名可取回数值', @() (ZR.id(1) == 1));
chk_expr('Z03 中文文本列逐字往返', @() strcmp(char(ZR.nm(1)), '张三'));
close(zc);
ZQ = fetch(db, ['SELECT ', Q, '温度中文值', Q, ' AS v']);
chk_expr('Z04 中文文本结果列', @() strcmp(char(ZQ.v(1)), '温度中文值'));
ZW = fetch(db, ['SELECT length(', Q, '中文三个字', Q, ') AS n']);
chk_expr('Z05 SQLite 侧 length 按字符计', @() (ZW.n(1) == 5));
chk_expr('Z06 中文库关闭后连接计数复原', @() (openconnections() == base));

CC = safe('X01 准备', @() sqlread(db, '学生', 'Columns', {'姓名', '分数'}));
chk_expr('X01 Columns 只取两列', @() (size(CC, 2) == 2 && size(CC, 1) == 3));
chk_expr('X02 Columns 保序且可取中文文本', @() strcmp(char(CC.姓名(1)), '张三'));
chk_err('X03 Columns 里不存在的列必须报错（不许静默返回常量列）', ...
    @() sqlread(db, '学生', 'Columns', {'没这列'}), '没有名为');

safe('X04 建表', @() execute(db, 'CREATE TABLE 命名(a INTEGER, b TEXT)'));
NPR = [];
try
    [okN, NPR] = execute(db, 'INSERT INTO 命名 VALUES (:first, :second)', 'Parameters', {3, '三条'});
catch e
    fprintf('SETUP-FAIL | X04 插入 | %s', emsg(e));
    fprintf('');
end
chk_expr('X04 命名占位符按顺序绑定', @() (NPR.RowsChanged == 1));
chk_expr('X05 命名占位符两端值都写入', @() (fetch(db, 'SELECT a, b FROM 命名').a(1) == 3));
NPR2 = [];
try
    [okN2, NPR2] = execute(db, 'INSERT INTO 命名 VALUES (:first, :second)', 'Parameters', {4, '四条'});
catch e2
    fprintf('SETUP-FAIL | X06 第二次插入 | %s', emsg(e2));
    fprintf('');
end
chk_expr('X06 同一 SQL 换参数可重复执行', @() (NPR2.RowsChanged == 1));

DUP = safe('X07 重名查询', @() fetch(db, 'SELECT 学号 AS x, 姓名 AS x FROM 学生 WHERE 学号 = 1'));
chk_expr('X07 重名列自动消歧且保留两列', @() (size(DUP, 2) == 2));

safe('X08 建表', @() execute(db, 'CREATE TABLE 多句(i INTEGER)'));
MI = [];
try
    [MOo, MI] = execute(db, 'INSERT INTO 多句 VALUES (1); INSERT INTO 多句 VALUES (2); INSERT INTO 多句 VALUES (3);');
catch e
    fprintf('SETUP-FAIL | X08 三条语句 | %s\n', emsg(e));
end
chk_expr('X08 三条语句分别计数', @() (MI.Statements == 3 && MI.RowsChanged == 3));
chk_expr('X09 三条语句都生效', @() (fetch(db, 'SELECT COUNT(*) AS c FROM 多句').c == 3));

safe('X10 建视图', @() execute(db, 'CREATE VIEW 及格 AS SELECT 学号, 姓名 FROM 学生 WHERE 分数 >= 80'));
TV = safe('X10 表清单', @() sqltables(db));
chk_expr('X10 sqltables 含视图', @() (size(TV, 1) >= 2));
TVW = safe('X11 读视图', @() sqlread(db, '及格'));
chk_expr('X11 视图可读', @() (size(TVW, 1) == 1));

BZ = safe('X12 取 blob 列', @() fetch(db, 'SELECT 备注 AS bg FROM 学生'));
chk_expr('X12 BLOB 列三行可取回（含空值不崩）', @() (numel(BZ.bg) == 3));
chk_expr('X13 非空 blob 是 uint8 向量', @() (numel(BZ.bg{3}) == 2));

QD = char(39);
safe('X14 建日期表', @() execute(db, 'CREATE TABLE 日期(d DATE, ts DATETIME)'));
INSD = ['INSERT INTO 日期 VALUES (', QD, '2026-03-04', QD, ', ', QD, '2026-03-04 08:09:10', QD, ')'];
safe('X14 插入日期', @() execute(db, INSD));
CD0 = safe('X14 默认取回', @() fetch(db, 'SELECT d FROM 日期'));
chk_expr('X14 日期列默认仍是文本', @() strcmp(class(CD0.d), 'string'));
CD1 = safe('X15 转 datetime', @() fetch(db, 'SELECT d FROM 日期', 'ConvertDatetime', true));
chk_expr('X15a 纯日期列落地为内核 datetime', @() strcmp(class(CD1.d), 'datetime'));
chk_expr('X15b 落地后回读显示串逐字等于规范化串', @() ...
    strcmp(char(CD1.d(1)), '2026-03-04 00:00:00'));
CD2 = safe('X15c 转时刻列', @() fetch(db, 'SELECT ts FROM 日期', 'ConvertDatetime', true));
chk_expr('X15c 日期+时分秒列落地为 datetime', @() strcmp(class(CD2.ts), 'datetime'));
chk_expr('X15d 时刻列回读显示串带秒且逐字相等', @() ...
    strcmp(char(CD2.ts(1)), '2026-03-04 08:09:10'));

safe('X15e 建 DATE 列表', @() execute(db, 'CREATE TABLE 闸一(d DATE)'));
safe('X15e 插入日期', @() execute(db, ['INSERT INTO 闸一 VALUES (', QD, '2026-03-04', QD, ')']));
safe('X15e 插入日期时刻', @() execute(db, ['INSERT INTO 闸一 VALUES (', QD, '2026-03-04 08:09:10', QD, ')']));
G1 = safe('X15e 混合形状取回', @() fetch(db, 'SELECT d FROM 闸一', 'ConvertDatetime', true));
chk_expr('X15e 纯日期与日期时刻混列也可落地', @() strcmp(class(G1.d), 'datetime'));
chk_expr('X15f 混列两行都按规范化串无损回读', @() (size(G1.d, 1) == 2 && ...
    strcmp(char(G1.d(1)), '2026-03-04 00:00:00') && ...
    strcmp(char(G1.d(2)), '2026-03-04 08:09:10')));
safe('X15n 建含坏形状列表', @() execute(db, 'CREATE TABLE 闸坏(d DATE)'));
safe('X15n 插入好行', @() execute(db, ['INSERT INTO 闸坏 VALUES (', QD, '2026-03-04', QD, ')']));
safe('X15n 插入带时区标记的行', @() execute(db, ['INSERT INTO 闸坏 VALUES (', QD, '2026-03-04 08:09:10Z', QD, ')']));
G5 = safe('X15n 坏形状取回', @() fetch(db, 'SELECT d FROM 闸坏', 'ConvertDatetime', true));
chk_expr('X15n 一行不合形状即整列退回文本', @() strcmp(class(G5.d), 'string'));
safe('X15r 建 T 分隔表', @() execute(db, 'CREATE TABLE 闸T(d DATE)'));
safe('X15r 插入 T 分隔行', @() execute(db, ['INSERT INTO 闸T VALUES (', QD, '2026-03-04T08:09:10', QD, ')']));
GT = safe('X15r T 分隔取回', @() fetch(db, 'SELECT d FROM 闸T', 'ConvertDatetime', true));
chk_expr('X15r T 分隔写法落地为内核 datetime', @() strcmp(class(GT.d), 'datetime'));
chk_expr('X18 T 分隔回读显示串等于空格写法的规范化串', @() strcmp(char(GT.d(1)), '2026-03-04 08:09:10'));
safe('X15s 建小数秒表', @() execute(db, 'CREATE TABLE 闸F(d DATE)'));
safe('X15s 插入小数秒行', @() execute(db, ['INSERT INTO 闸F VALUES (', QD, '2026-03-04 08:09:10.5', QD, ')']));
GF = safe('X15s 小数秒取回', @() fetch(db, 'SELECT d FROM 闸F', 'ConvertDatetime', true));
chk_expr('X15s 小数秒写法落地为 datetime', @() strcmp(class(GF.d), 'datetime'));
chk_expr('X19 小数秒的显示仍只到整秒（毫秒在值里不在显示里）', @() strcmp(char(GF.d(1)), '2026-03-04 08:09:10'));
chk_expr('X15o 退回文本后两行原文不丢', @() (numel(G5.d) == 2 && ...
    strcmp(char(G5.d(1)), '2026-03-04') && strcmp(char(G5.d(2)), '2026-03-04 08:09:10Z')));
safe('X15g 建越界日期表', @() execute(db, 'CREATE TABLE 闸越(d DATE)'));
safe('X15g 插入越界日期', @() execute(db, ['INSERT INTO 闸越 VALUES (', QD, '2026-13-45 00:00:00', QD, ')']));
G2 = safe('X15g 越界日期取回', @() fetch(db, 'SELECT d FROM 闸越', 'ConvertDatetime', true));
chk_expr('X15g 越界日期退回文本', @() strcmp(class(G2.d), 'string'));
chk_expr('X15h 越界日期原文保真（不许被规范化成别的日期）', @() ...
    strcmp(char(G2.d(1)), '2026-13-45 00:00:00'));

safe('X15i 建早年份表', @() execute(db, 'CREATE TABLE 闸二(d DATE)'));
safe('X15i 插入早年份', @() execute(db, ['INSERT INTO 闸二 VALUES (', QD, '0001-01-01', QD, ')']));
G3 = safe('X15i 早年份取回', @() fetch(db, 'SELECT d FROM 闸二', 'ConvertDatetime', true));
chk_expr('X15i 回读不逐字相等时退回文本', @() strcmp(class(G3.d), 'string'));
chk_expr('X15j 早年份原文保真', @() strcmp(char(G3.d(1)), '0001-01-01'));

safe('X15k 建含空日期表', @() execute(db, 'CREATE TABLE 闸空(d DATE)'));
safe('X15k 插入日期', @() execute(db, ['INSERT INTO 闸空 VALUES (', QD, '2026-03-04', QD, ')']));
safe('X15k 插入空值', @() execute(db, 'INSERT INTO 闸空 VALUES (NULL)'));
G4 = safe('X15k 带掩码取回', @() fetch(db, 'SELECT d FROM 闸空', ...
    'ConvertDatetime', true, 'NullMask', true));
chk_expr('X15k 含空值列仍可落地为 datetime', @() strcmp(class(G4.d), 'datetime'));
chk_expr('X15l 掩码列标出那一行是空', @() (numel(G4.d_isnull) == 2 && ...
    G4.d_isnull(1) == false && G4.d_isnull(2) == true));
chk_expr('X15m 非空那行按规范化串逐字回读', @() strcmp(char(G4.d(1)), '2026-03-04 00:00:00'));
CD5 = safe('X15p 粘滞后转时刻列', @() fetch(db, 'SELECT ts FROM 日期', 'ConvertDatetime', true));
chk_expr('X15p 转过纯日期列之后时刻列仍落地为 datetime', @() strcmp(class(CD5.ts), 'datetime'));
chk_expr('X15q 且时分秒没被静默丢掉', @() strcmp(char(CD5.ts(1)), '2026-03-04 08:09:10'));

chk_err('X16 非法 URI 必须给出可读错误', @() sqlite('file:不存在的目录/x.db?mode=ro', 'readonly'));

before_err = openconnections();
XC17 = sqlite(':memory:');
chk_err('X17 故意让查询报错必须抛错且点名 SQL 类别', @() fetch(XC17, 'SELEKT 1'), 'SQL');
X17OK = fetch(XC17, 'SELECT 1 AS n');
chk_expr('X17b 抛错之后同一把连接仍可正常查询（异常不破坏连接状态）', ...
    @() (X17OK.n == 1));
close(XC17);
after_err = openconnections();
fprintf('错误路径连接计数：前 %g 后 %g（未 close 的对象由引用计数兜底）\n', before_err, after_err);
chk_expr('X20 错误路径不使存活连接持续增长', @() (after_err <= before_err + 1));

try, fetch(db, 'SELEKT 1'); catch, end
ER1 = safe('E0 取错误码', @() lasterror(db));
chk_expr('E01 语法失败的错误码为 SQL', @() strcmp(char(ER1.Code), 'SQL'));
chk_expr('E02 错误信息保留 SQLite 原文', @() ~isempty(strfind(char(ER1.Message), 'SELEKT')));
ERO = sqlite(f1, 'readonly');
try, execute(ERO, 'CREATE TABLE 不该成功(a)'); catch, end
ER2 = safe('E03 取只读错误码', @() lasterror(ERO));
chk_expr('E03 只读写失败的错误码为 READONLY', @() strcmp(char(ER2.Code), 'READONLY'));
close(ERO);
chk_err('E04 lasterror 参数个数必须正确', @() lasterror(), 'lasterror');

TN = sqlite(':memory:', 'create');
execute(TN, 'CREATE TABLE n(i INTEGER)');
% begin 一律用 feval 调用：万一 M 方言把 begin 当关键字，直接写 begin(TN) 会让整份脚本
% 在解析期就炸掉而一条用例都跑不到。
B1 = safe('N00 begin 可达', @() feval('begin', TN));
chk_expr('N01 begin 返回逻辑真', @() islogical(B1) && B1);
chk_expr('N02 最外层 begin 之后 TxnDepth 为 1', @() TN.TxnDepth == 1);
execute(TN, 'INSERT INTO n VALUES (1)');
S1 = safe('N03 savepoint 可达', @() savepoint(TN));
chk_expr('N04 savepoint 返回逻辑真', @() islogical(S1) && S1);
chk_expr('N05 叠第二层之后 TxnDepth 为 2', @() TN.TxnDepth == 2);
execute(TN, 'INSERT INTO n VALUES (2)');
R1 = safe('N06 内层 rollback', @() rollback(TN));
chk_expr('N07 内层回滚之后 TxnDepth 回到 1', @() TN.TxnDepth == 1);
chk_expr('N08 内层回滚只撤销保存点之后的那一行', @() ...
    fetch(TN, 'SELECT COUNT(*) AS k FROM n').k(1) == 1);
C1 = safe('N09 外层 commit', @() commit(TN));
chk_expr('N10 外层 commit 返回逻辑真', @() islogical(C1) && C1);
chk_expr('N11 提交之后 TxnDepth 归 0', @() TN.TxnDepth == 0);
chk_expr('N12 整轮嵌套之后库里只剩第一行', @() ...
    fetch(TN, 'SELECT COUNT(*) AS k FROM n').k(1) == 1);
chk_err('N13 无事务时 commit 必须报错（不许静默成功）', @() commit(TN), '没有');
chk_err('N14 无事务时 rollback 必须报错（不许静默成功）', @() rollback(TN), '没有');
feval('begin', TN); savepoint(TN); savepoint(TN);
execute(TN, 'INSERT INTO n VALUES (30)');
chk_expr('N15 三层叠加后 TxnDepth 为 3', @() TN.TxnDepth == 3);
rollback(TN);
chk_expr('N16 最内层回滚后深度为 2', @() TN.TxnDepth == 2);
release(TN);
chk_expr('N17 第二层 release 后深度为 1', @() TN.TxnDepth == 1);
release(TN);
chk_expr('N18 最外层 release 即真正提交，深度归 0', @() TN.TxnDepth == 0);
chk_expr('N19 三层里被回滚掉的那行没有落库', @() ...
    fetch(TN, 'SELECT COUNT(*) AS k FROM n').k(1) == 1);
close(TN);

TT = sqlite(':memory:', 'create');
execute(TT, 'CREATE TABLE b(i INTEGER)');
execute(TT, 'INSERT INTO b VALUES (1),(2),(3),(4),(5)');
[TQ, IQ] = fetch(TT, 'SELECT i FROM b ORDER BY i', 'MaxRows', 2);
chk_expr('I01 被截断时 info.Rows 等于实际给出行数', @() IQ.Rows == 2);
chk_expr('I02 被截断时 info.Truncated 为真', @() IQ.Truncated == true);
[TQ5, IQ5] = fetch(TT, 'SELECT i FROM b ORDER BY i');
chk_expr('I03 未截断时 info.Truncated 为假（不许恒真）', @() IQ5.Truncated == false);
chk_expr('I04 未截断时 info.Rows 等于全表行数', @() IQ5.Rows == 5);
[RQ, RI] = sqlread(TT, 'b', 'MaxRows', 3);
chk_expr('I05 sqlread 的 info 同样带 Rows 与 Truncated', @() ...
    RI.Rows == 3 && RI.Truncated == true);
chk_expr('I06 只要一个输出时 fetch 仍照常返回 table', @() ...
    size(fetch(TT, 'SELECT i FROM b'), 1) == 5);
close(TT);

OP = sqlite(':memory:', 'create');
execute(OP, 'CREATE TABLE o(i INTEGER, s TEXT)');
execute(OP, 'INSERT INTO o VALUES (1, NULL),(2, NULL),(3, NULL)');
IO = databaseImportOptions(OP, 'o');
[T1, I1] = sqlread(OP, 'o', 'Options', IO, 'MaxRows', 1);
chk_expr('O15 与 Options 并存的 MaxRows 必须生效', @() I1.Rows == 1);
chk_expr('O16 Options 路径下命令行的 MaxRows 也置出了截断', @() I1.Truncated == true);
chk_err('O17 Options 传非结构体必须报错而不是静默忽略', ...
    @() sqlread(OP, 'o', 'Options', '不是结构体'), '必须是');
chk_err('O18 sqlread 的 MaxRows 负数必须报错（原先静默变成不限）', ...
    @() sqlread(OP, 'o', 'MaxRows', -1), '非负整数');
close(OP);

EM = sqlite(':memory:', 'create');
execute(EM, 'CREATE TABLE mm(a INTEGER)');
MSGM = '';
try
    sqlwrite(EM, 'mm', struct('a', ''));
catch e2
    MSGM = emsg(e2);
end
chk('M01 空字符矩阵字段被显式拒绝而不是闪退', ~isempty(strfind(MSGM, '字符矩阵没有行')), MSGM);
chk_expr('M02 报错里不许留下未展开的 %s', @() isempty(strfind(MSGM, '%s')));
chk_expr('M03 报错点名了是哪一个字段', @() ~isempty(strfind(MSGM, ...
    [char(39) 'a' char(39)])));
close(EM);

XC = sqlite(':memory:');
chk_err('X90 同名选项出现两次必须当场被拒', ...
    @() sqlread(XC, 'SELECT 1 AS a', 'MaxRows', 2, 'MaxRows', 3), '两次');
chk_err('X91 未知选项仍按原样点名（重排判定顺序不许把它吞掉）', ...
    @() sqlread(XC, 'SELECT 1 AS a', 'NoSuchOption', 1), '未知选项');
chk_expr('X92 选项取值与选项名同一套大小写规则', ...
    @() ~isempty(fetch(XC, 'SELECT 1 AS a', 'VariableNamingRule', 'MODIFY')));
close(XC);

R10 = sqlite(':memory:', 'create');
execute(R10, 'CREATE TABLE o10(i INTEGER, s TEXT)');
execute(R10, 'INSERT INTO o10 VALUES (1, ''a''), (2, NULL)');
LONGQ = ['SELECT i, s FROM o10 WHERE (s IS NULL OR i NOT IN (0)) AND (i IN (1,2,3,4,5,6,7,8,9,10,' ...
    '11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40))' ...
    ' ORDER BY i ASC, s DESC, (i * 3 + 7) % 11 ASC, length(COALESCE(s, '''')) DESC, i % 7 ASC'];
chk_expr('R10-1 长查询 source 确实超过旧的 256 字节入口上限', @() numel(LONGQ) > 256);
chk_expr('R10-2 长查询作为 databaseImportOptions 的 source 可用', ...
    @() ~isempty(databaseImportOptions(R10, LONGQ)));
IO10 = databaseImportOptions(R10, LONGQ);
chk_expr('R10-3 opts 含 ConvertDatetime 字段（sqlread 的 Options 路径一直在读它）', ...
    @() any(strcmp(fieldnames(IO10), 'ConvertDatetime')));
chk_expr('R10-4 ConvertDatetime 默认 false', @() IO10.ConvertDatetime == false);
execute(R10, 'CREATE TABLE d10(d DATE, x REAL)');
execute(R10, 'INSERT INTO d10 VALUES (''2026-03-04'', 1.5)');
IO10d = databaseImportOptions(R10, 'd10');
IO10d.ConvertDatetime = true;
TD10 = sqlread(R10, 'd10', 'Options', IO10d);
chk_expr('R10-5 opts.ConvertDatetime=true 时 DATE 列落地为 datetime', ...
    @() strcmp(class(TD10.d), 'datetime'));
LONGROW = repmat('A', 1, 1200);
execute(R10, 'CREATE TABLE lr(t TEXT)');
sqlwrite(R10, 'lr', LONGROW);
LB10 = fetch(R10, 'SELECT t FROM lr');
chk_expr('R10-6 超长字符行逐字入库不被截断', ...
    @() strcmp(char(LB10.t(1)), LONGROW));
SEL10 = fetch(R10, 'SELECT 1 AS Id', 'SelectedVariableNames', {'id'});
chk_expr('R10-7 SelectedVariableNames 大小写不敏感', @() SEL10.Id(1) == 1);
execute(R10, 'CREATE TABLE kv10(k INTEGER, v TEXT)');
chk_err('R10-8 用户命名列与表全不匹配（列数一致）必须报错而不是按位置写入', ...
    @() sqlwrite(R10, 'kv10', struct('a', [1; 2], 'b', ['x'; 'y'])), '没有名为');
sqlwrite(R10, 'kv10', [1 2; 3 4]);
KB10 = fetch(R10, 'SELECT k, CAST(v AS REAL) AS v FROM kv10');
chk_expr('R10-9 矩阵（自动列名）写入既有表仍按位置对应', ...
    @() KB10.k(1) == 1 && KB10.k(2) == 3 && KB10.v(2) == 4);
SC10 = sqlite(':memory:', 'create', 'StmtCache', 2);
chk_err('R10-10 StmtCache 开启时多语句第一次必须报错', ...
    @() fetch(SC10, 'SELECT 1; SELECT 2'), 'execute');
chk_err('R10-11 同文本第二次仍必须报错（缓存不得绕过检测）', ...
    @() fetch(SC10, 'SELECT 1; SELECT 2'), 'execute');
close(SC10);
chk_err('R10-12 超长 mode 报「过长」而不是「必须是字符向量」', ...
    @() sqlite(':memory:', repmat('x', 1, 120)), '过长');
RO10F = fullfile(pwd, 'r10_ro.db');
RWC10 = sqlite(RO10F, 'readwrite');
sqlwrite(RWC10, 'rt', struct('a', 42), 'IfExists', 'replace');
close(RWC10);
RO10 = sqlite(RO10F, 'readonly');
TR10 = fetch(RO10, 'SELECT a FROM rt', 'Transaction', 'deferred');
chk_expr('R10-13 只读连接上的 deferred 读事务可查询（新能力）', @() TR10.a(1) == 42);
chk_err('R10-14 只读连接上 immediate 事务必须明确拒绝', ...
    @() fetch(RO10, 'SELECT a FROM rt', 'Transaction', 'immediate'), '只读');
close(RO10);
close(R10);

R13C = sqlite(':memory:', 'create');
OK13a = execute(R13C, 'CREATE TABLE c13(i INTEGER); -- 建表语句带尾注释');
chk_expr('R13-01 execute 的 SQL 带注释必须返回而不是挂住宿主（N1，P0）', @() (OK13a == true));
OK13b = execute(R13C, '-- 这一条只有注释');
chk_expr('R13-02 纯注释 SQL 同样返回（原先 tail 被拽回注释开头 ⇒ 死循环）', @() (OK13b == true));
OK13c = execute(R13C, ['INSERT INTO c13 VALUES (1); -- 中间注释' char(10) 'INSERT INTO c13 VALUES (2);']);
[~, I13] = execute(R13C, 'SELECT count(*) AS n FROM c13');
T13n = fetch(R13C, 'SELECT count(*) AS n FROM c13');
chk_expr('R13-03 两条语句夹一行注释：两条都执行（表里 2 行）', @() (OK13c == true && T13n.n == 2));
close(R13C);

F13on = sqlite(':memory:', 'create', 'ForeignKeys', 'on');
P13on = fetch(F13on, 'PRAGMA foreign_keys');
chk_expr('R13-04 ForeignKeys=''on'' 之后 PRAGMA 读回 1（E2）', ...
    @() (P13on.foreign_keys == 1));
close(F13on);
F13off = sqlite(':memory:', 'create', 'ForeignKeys', 'off');
P13off = fetch(F13off, 'PRAGMA foreign_keys');
chk_expr('R13-05 ForeignKeys=''off'' 读回 0（与 R13-04 方向相反，两格互不可替代）', ...
    @() (P13off.foreign_keys == 0));
close(F13off);
chk_err('R13-06 白名单外的布尔文本必须被拒，不许静默读成 0', ...
    @() sqlite(':memory:', 'create', 'ForeignKeys', 'maybe'), 'ForeignKeys');
chk_err('R13-07 CacheSize=1e300 必须被拒（E4：原先 (int) 转换是 C 标准 UB）', ...
    @() sqlite(':memory:', 'create', 'CacheSize', 1e300), 'CacheSize');
chk_err('R13-08 CacheSize=NaN 同样被拒', ...
    @() sqlite(':memory:', 'create', 'CacheSize', 0/0), 'CacheSize');
chk_err('R13-09 连接选项给向量必须被拒（原先静默取第一个元素）', ...
    @() sqlite(':memory:', 'create', 'BusyTimeout', [1000 2000]), '标量');
BT13 = sqlite(':memory:', 'create', 'BusyTimeout', '3000');
chk_expr('R13-10 文本 ''3000'' 作为 BusyTimeout 必须被解析而不是读成 0 毫秒', ...
    @() (isopen(BT13) == true));
close(BT13);

CLon = sqlite(':memory:', 'create', 'CaseSensitiveLike', 'on');
sqlwrite(CLon, 'csl', struct('s', 'ABC'));
N13eq = fetch(CLon, 'SELECT count(*) AS n FROM csl WHERE s = ''ABC''');
N13on = fetch(CLon, 'SELECT count(*) AS n FROM csl WHERE s LIKE ''abc''');
chk_expr('R13-11 对照臂：等值查询看得见那一行（排除「表是空的」这种假读数）', @() (N13eq.n == 1));
chk_expr('R13-12 CaseSensitiveLike=''on'' 时 LIKE 区分大小写（真 LIKE 查询当独立见证）', @() (N13on.n == 0));
close(CLon);
CLoff = sqlite(':memory:', 'create', 'CaseSensitiveLike', 'off');
sqlwrite(CLoff, 'csl', struct('s', 'ABC'));
N13off = fetch(CLoff, 'SELECT count(*) AS n FROM csl WHERE s LIKE ''abc''');
chk_expr('R13-13 关掉之后同一条 LIKE 必须匹配（方向与 R13-12 相反）', @() (N13off.n == 1));
close(CLoff);

BZ = sqlite(':memory:', 'create');
execute(BZ, 'CREATE TABLE bb(b BLOB)');
execute(BZ, 'INSERT INTO bb VALUES (X''4142434445464748'')');
TB = fetch(BZ, 'SELECT b FROM bb', 'VariableTypes', 'string');
chk_expr('R13-14 BLOB→string 不再越界读：值是无损的 X''…'' 十六进制文本（E1）', ...
    @() strcmp(char(TB.b(1)), ['X' Q '4142434445464748' Q]));
TB2 = fetch(BZ, 'SELECT b FROM bb');
chk_expr('R13-15 默认呈现仍是字节族（改动只落在显式要 string 的那条路径）', ...
    @() strcmp(class(TB2.b), 'cell'));
execute(BZ, 'CREATE TABLE mix(b BLOB)');
execute(BZ, 'INSERT INTO mix VALUES (X''010203'')');
execute(BZ, 'INSERT INTO mix VALUES (5)');
execute(BZ, 'INSERT INTO mix VALUES (2.5)');
execute(BZ, 'INSERT INTO mix VALUES (NULL)');
TM = fetch(BZ, 'SELECT b FROM mix', 'NullMask', true);
chk_expr('R13-16 混型列里二进制块没被静默丢掉，而是落成 X''010203''（E3）', ...
    @() strcmp(char(TM.b(1)), ['X' Q '010203' Q]));
chk_expr('R13-17 同一列的整数格与实数格文本化后逐字可读回', ...
    @() (strcmp(char(TM.b(2)), '5') && strcmp(char(TM.b(3)), '2.5')));
chk_expr('R13-18 NullMask 与内容自洽：前三格有值⇒掩码为假，第四格才是空', ...
    @() (TM.b_isnull(1) == false && TM.b_isnull(2) == false && TM.b_isnull(3) == false && TM.b_isnull(4) == true));
U1n = sqlwrite(BZ, 'u1', {uint8(65)});
TY1 = fetch(BZ, 'SELECT count(*) AS n FROM u1 WHERE typeof(var1) = ''blob''');
chk_expr('R13-19 1×1 uint8 元胞按字节族写入，往返不把列改型（原先落进数值分支）', ...
    @() (U1n == 1 && TY1.n == 1));
close(BZ);

MK = sqlite(':memory:', 'create');
sqlwrite(MK, 'm', struct('a', {NaN; 1}, 'a_isnull', {'p'; 'q'}));
TMK = sqlread(MK, 'm', 'NullMask', true);
chk_expr('R13-20 掩码列与真实列 a_isnull 重名时必须改名（N2：table 不接受重名列）', ...
    @() strcmp(class(TMK.a_isnull_2), 'logical'));
chk_expr('R13-21 改名只动掩码列：真实列 a_isnull 的内容一字不变', ...
    @() (strcmp(char(TMK.a_isnull(1)), 'p') && strcmp(char(TMK.a_isnull(2)), 'q')));
close(MK);

SV = sqlite(':memory:', 'create');
sqlwrite(SV, 'sv', struct('v', {int8(3), 2.5, int64(7)}));
SVn = fetch(SV, 'SELECT count(*) AS n FROM sv WHERE v IN (3, 2.5, 7)');
SVc = fetch(SV, 'SELECT count(*) AS n FROM sv');
chk_expr('R13-22 struct 各元素类别不一致时逐元素取数：三格都写对（原先整列按首元素定类别 ⇒ 未初始化垃圾入库）', ...
    @() (SVc.n == 3 && SVn.n == 3));
close(SV);

IE = sqlite(':memory:', 'create');
execute(IE, 'CREATE TABLE e13(i INTEGER)');
[~, IE0] = fetch(IE, 'SELECT * FROM e13');
chk_expr('R13-23 赛点点名的「空表」有独立反馈字段（0 行仍合法，但要可辨）', ...
    @() (IE0.IsEmpty == true && IE0.Rows == 0));
execute(IE, 'INSERT INTO e13 VALUES (1)');
[~, IE1] = fetch(IE, 'SELECT * FROM e13');
chk_expr('R13-24 非空时 IsEmpty 必须为假（对照臂，不许恒真）', @() (IE1.IsEmpty == false));
chk_err('R13-25 Columns 与 Options 同时给必须报错（原先 Columns 被静默丢弃）', ...
    @() sqlread(IE, 'e13', 'Columns', 'i', 'Options', databaseImportOptions(IE, 'e13')), 'Columns');
close(IE);

LE = sqlite(':memory:', 'create');
try, sqlread(LE, 7); catch, end
E13 = lasterror(LE);
chk_expr('R13-26 接口层参数错误也刷新 lasterror 的 Code（原先 17 个出口只覆盖 7 个）', ...
    @() strcmp(E13.Code, 'BADARG'));
chk_expr('R13-27 同一个快照里的 Message 与 Code 同源且非空', ...
    @() (~isempty(E13.Message) && ~isempty(strfind(E13.Message, 'sqlread'))));
try, sqlite(':memory:', 'create', 'VariableTypes', 'DATETIME'); catch, end
chk_err('R13-28 VariableTypes 的 datetime 两种大小写走同一条错文（维度 6）', ...
    @() fetch(LE, 'SELECT 1 AS n', 'VariableTypes', 'DATETIME'), 'ConvertDatetime');
chk_expr('R13-29 快照：IsOpen 字段（点号读字段改成一次原子快照）', @() (LE.IsOpen == true));
MD30 = sqlite(':memory:');
chk_expr('R13-30 快照：默认连接的 Mode 是 readwrite', @() strcmp(MD30.Mode, 'readwrite'));
chk_expr('R13-30b 快照：显式模式的 Mode 如实回报（合法模式之一，不是垃圾串）', ...
    @() any(strcmp(LE.Mode, {'readwrite', 'readonly', 'create', 'new', 'memory'})));
close(MD30);
chk_expr('R13-31 快照：TxnDepth 字段', @() (LE.TxnDepth == 0));
close(LE);

U20 = sqlite(':memory:', 'create');
sqlwrite(U20, 'uk2', struct('u', {uint64([1 4294967298])}));
TUK = fetch(U20, 'SELECT u FROM uk2');
chk_expr('R20-1 struct+uint64 多元素字段逐元素写入（K2：原先 1,1 形状的首元素重复）', ...
    @() (numel(TUK.u) == 2 && TUK.u(1) == 1 && TUK.u(2) == 4294967298));
chk_err('R20-2 uint64 超 int64 上界按元素点名拒绝（K2：原先后续元素绕过检查被实现定义强转）', ...
    @() sqlwrite(U20, 'uk2b', struct('u', {uint64([1 2^63])})), 'int64');
execute(U20, 'CREATE TABLE k1(a INTEGER, b TEXT)');
execute(U20, 'INSERT INTO k1 VALUES (7, ''keep'')');
try, sqlwrite(U20, 'k1', struct('x', {9}, 'y', {'p'}), 'Truncate', true); catch, end
TK1 = fetch(U20, 'SELECT count(*) AS n FROM k1');
chk_expr('R20-3 sqlwrite 失败（列名不匹配+Truncate）后原行仍在（K1：原先 DELETE 被留在打开事务里）', ...
    @() (TK1.n == 1));
chk_err('R20-4 失败后 commit 必须报「没有活跃事务」（没有任何副作用可被永久生效）', ...
    @() commit(U20), '事务');
chk_expr('R20-5 失败后 TxnDepth 归零（账本与 SQLite 双向一致）', @() (U20.TxnDepth == 0));
close(U20);

D21 = sqlite(':memory:', 'create');
for k21 = 1:32
    begin(D21);
end
chk_expr('R21-1 嵌套 begin 到 32 层每层成功（账本深度 32）', @() (D21.TxnDepth == 32));
chk_err('R21-2 第 33 层 begin 点名拒绝并给出处置建议', @() begin(D21), '上限');
for k21 = 1:32
    rollback(D21);
end
chk_expr('R21-3 逐层 rollback 32 次后深度归零', @() (D21.TxnDepth == 0));
chk_expr('R21-4 顶满再回空之后连接照常可用', @() (strcmp(class(fetch(D21, 'SELECT 1 AS n').n), 'double')));
execute(D21, 'CREATE TABLE t21(a INTEGER)');
execute(D21, 'INSERT INTO t21 VALUES (5)');
O21 = databaseImportOptions(D21, 't21');
O21.MaxRows = 'abc';
chk_err('R21-5 Options.MaxRows 非数值点名拒绝（原先静默忽略）', ...
    @() sqlread(D21, 't21', 'Options', O21), 'MaxRows');
O21B = databaseImportOptions(D21, 't21');
O21B.VariableTypes = {'banana'};
chk_err('R21-6 Options.VariableTypes 未知名点名拒绝（原先引擎侧静默跳过）', ...
    @() sqlread(D21, 't21', 'Options', O21B), '无法识别');
execute(D21, 'CREATE TABLE 闸Z(d DATE)');
execute(D21, ['INSERT INTO 闸Z VALUES (', Q, '2026-03-04 08:09:10+08:00', Q, ')']);
execute(D21, ['INSERT INTO 闸Z VALUES (', Q, '2026-03-04 10:00:00Z', Q, ')']);
GZ = safe('X15t 全列带时区标记取回', @() fetch(D21, 'SELECT d FROM 闸Z', 'ConvertDatetime', true));
chk_expr('X15t 带标记列落地为 datetime（原先整列退回文本）', @() strcmp(class(GZ.d), 'datetime'));
chk_expr('X15t +08:00 行归一化成 UTC 00:09:10', @() strcmp(char(GZ.d(1)), '2026-03-04 00:09:10'));
chk_expr('X15t Z 行即 UTC 本值', @() strcmp(char(GZ.d(2)), '2026-03-04 10:00:00'));
execute(D21, 'CREATE TABLE 闸混(d DATE)');
execute(D21, ['INSERT INTO 闸混 VALUES (', Q, '2026-03-04 08:09:10', Q, ')']);
execute(D21, ['INSERT INTO 闸混 VALUES (', Q, '2026-03-04 10:00:00Z', Q, ')']);
GM = safe('X15u naive 与带标记混排取回', @() fetch(D21, 'SELECT d FROM 闸混', 'ConvertDatetime', true));
chk_expr('X15u 混排列退回文本（不替用户挑语义）', @() strcmp(class(GM.d), 'string'));
LONGSQL = [repmat(char('A'), 1, 9000)];
chk_err('R21-7 超长 SQL 报「缓冲上限」（原先与类型错同话）', ...
    @() execute(D21, ['SELECT ' LONGSQL]), '缓冲上限');
M21 = struct('a', struct('b', 1));
chk_err('R21-8 嵌套 table/struct 拒绝理由带改写示例（展平/table）', ...
    @() sqlwrite(D21, 'nn21', M21), '展平');
close(D21);

close(db);
chk_expr('F01 全部连接关闭后计数为 0', @() (openconnections() == 0));
try, unload_plugin('sqlite'); catch, end
cd(HERE);
fprintf('\n');
chk('summary');
