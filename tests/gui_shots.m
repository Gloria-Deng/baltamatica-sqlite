
% GUI_SHOTS  按顺序真跑录屏对应的 8 个镜头，抓屏上会出现的字面输出。
%   判决： 最后一行 GUI_SHOTS_OK shots=8；任何一镜抛错即 GUI_SHOTS_FAILED 并非零退出。
Q = char(39);
nfail = 0;

fprintf('SHOT1 BEGIN\n');
try
    load_plugin('sqlite');
    fprintf('SHOT1 version=%s\n', sqliteversion());
    conn = sqlite('demo_gui.db', 'create');
    fprintf('SHOT1 class=%s\n', class(conn));
catch e
    nfail = nfail + 1; fprintf('SHOT1 ERROR :: %s\n', char(e));
end
fprintf('SHOT1 END\n');

fprintf('SHOT2 BEGIN\n');
try
    fprintf('SHOT2 IsOpen=%s IsReadOnly=%s TxnDepth=%s Mode=%s\n', ...
        num2str(conn.IsOpen), num2str(conn.IsReadOnly), num2str(conn.TxnDepth), conn.Mode);
    fprintf('SHOT2 disp_class=%s\n', class(conn));
catch e
    nfail = nfail + 1; fprintf('SHOT2 ERROR :: %s\n', char(e));
end
fprintf('SHOT2 END\n');

fprintf('SHOT3 BEGIN\n');
try
    [ok3, info3] = execute(conn, 'DROP TABLE IF EXISTS 学生');
    [ok3b, info3b] = execute(conn, 'CREATE TABLE 学生(学号 INTEGER, 姓名 TEXT, 分数 REAL)');
    fprintf('SHOT3 ok=%s stmts=%s rowschanged=%s\n', num2str(ok3b), ...
        num2str(info3b.Statements), num2str(info3b.RowsChanged));
catch e
    nfail = nfail + 1; fprintf('SHOT3 ERROR :: %s\n', char(e));
end
fprintf('SHOT3 END\n');

fprintf('SHOT4 BEGIN\n');
try
    D4 = table([1; 2; 3], string(['张三'; '李四'; '王五']), [92.5; 78.0; 0/0], ...
        'VariableNames', {'学号', '姓名', '分数'});
    n4 = sqlwrite(conn, '学生', D4);
    fprintf('SHOT4 written=%s\n', num2str(n4));
catch e
    nfail = nfail + 1; fprintf('SHOT4 ERROR :: %s\n', char(e));
end
fprintf('SHOT4 END\n');

fprintf('SHOT5 BEGIN\n');
try
    T5 = sqlread(conn, '学生');
    fprintf('SHOT5 class=%s rows=%s cols=%s\n', class(T5), num2str(size(T5, 1)), ...
        num2str(size(T5, 2)));
    fprintf('SHOT5 row3_score_isnan=%s\n', num2str(isnan(T5.分数(3))));
catch e
    nfail = nfail + 1; fprintf('SHOT5 ERROR :: %s\n', char(e));
end
fprintf('SHOT5 END\n');

fprintf('SHOT6 BEGIN\n');
try
    T6 = fetch(conn, 'SELECT 姓名, 分数 FROM 学生 WHERE 分数 > ?1', 'Parameters', {80});
    fprintf('SHOT6 rows=%s name=%s\n', num2str(size(T6.姓名, 1)), char(T6.姓名(1)));
catch e
    nfail = nfail + 1; fprintf('SHOT6 ERROR :: %s\n', char(e));
end
fprintf('SHOT6 END\n');

fprintf('SHOT7 BEGIN\n');
try
    execute(conn, 'BEGIN');
    d7 = conn.TxnDepth;
    sqlwrite(conn, '学生', table([4], string(['赵六']), [66.0], ...
        'VariableNames', {'学号', '姓名', '分数'}));
    mid7 = size(sqlread(conn, '学生'), 1);
    execute(conn, 'ROLLBACK');
    n7 = size(sqlread(conn, '学生'), 1);
    fprintf('SHOT7 depth_during_raw_txn=%s rows_before_rollback=%s rows_after_rollback=%s\n', ...
        num2str(d7), num2str(mid7), num2str(n7));
catch e
    nfail = nfail + 1; fprintf('SHOT7 ERROR :: %s\n', char(e));
end
try
    rollback(conn);
    fprintf('SHOT7 rollback_without_txn_UNEXPECTEDLY_OK\n');
    nfail = nfail + 1;
catch e
    fprintf('SHOT7 rollback_without_txn_msg=%s\n', strtrim(char(e)));
end
fprintf('SHOT7 END\n');

fprintf('SHOT8 BEGIN\n');
try
    execute(conn, 'DROP TABLE IF EXISTS 日历');
    execute(conn, 'CREATE TABLE 日历(id INTEGER, 日子 DATE)');
    sqlwrite(conn, '日历', table([1], string(['2026-03-04']), ...
        'VariableNames', {'id', '日子'}));
    R8 = sqlread(conn, '日历', 'ConvertDatetime', true);
    fprintf('SHOT8 class=%s char=%s\n', class(R8.日子), char(R8.日子(1)));
    R8b = fetch(conn, 'SELECT id, 日子 FROM 日历 WHERE id = 1', 'ConvertDatetime', true);
    fprintf('SHOT8 fetch_class=%s fetch_char=%s\n', class(R8b.日子), char(R8b.日子(1)));
catch e
    nfail = nfail + 1; fprintf('SHOT8 ERROR :: %s\n', char(e));
end
try
    close(conn);
    fprintf('SHOT8 isopen_after_close=%s\n', num2str(isopen(conn)));
catch e
    nfail = nfail + 1; fprintf('SHOT8 close ERROR :: %s\n', char(e));
end
try
    close(conn);
    fprintf('SHOT8 second_close_UNEXPECTEDLY_OK\n');
catch e
    fprintf('SHOT8 second_close_msg=%s\n', char(e));
end
fprintf('SHOT8 END\n');

if nfail > 0
    fprintf('GUI_SHOTS_FAILED failing_shots=%d\n', nfail);
    error('gui_shots: %d 镜抛错', nfail);
end
fprintf('GUI_SHOTS_OK shots=8\n');
