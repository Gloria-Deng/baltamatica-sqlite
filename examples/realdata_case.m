
% REALDATA_CASE  第三个科学计算场景：**真实观测数据**的落库与 SQL 侧问答。
%   判决： 最后一行 REALDATA_OK；任何断言不过 -> REALDATA_FAILED 并非零退出。
Q = char(39);
root = fileparts(fileparts(mfilename('fullpath')));
csvf = fullfile(root, 'data', 'ghcn_wuhan_2019.csv');
dbf  = fullfile(root, 'tests', '_work', 'realdata_case.db');

fid = fopen(csvf, 'r');
assert(fid > 0, '打不开 data/ghcn_wuhan_2019.csv');
hdr = fgetl(fid);
okhdr = isa(hdr, 'char');
if isempty(strfind(hdr, 'DATE')), okhdr = 0; end
assert(okhdr, '源文件表头里没有 DATE 列，形状变了');
CAP = 1024;
st = cell(CAP, 1);
dt = cell(CAP, 1);
VAL = nan(CAP, 4);
r = 0;
while 1
    ln = fgetl(fid);
    if ~ischar(ln), break; end
    if isempty(strtrim(ln)), continue; end
    p = [0 strfind(ln, ',') numel(ln) + 1];
    assert(numel(p) - 1 == 6, '源文件某行的字段数不是 6，逐字段解不可信');
    r = r + 1;
    assert(r <= CAP, '行数超过预分配，把 CAP 调大');
    st{r} = strrep(ln(p(1) + 1 : p(2) - 1), '"', '');
    dt{r} = strrep(ln(p(2) + 1 : p(3) - 1), '"', '');
    for j = 3:6
        s = strtrim(ln(p(j) + 1 : p(j + 1) - 1));
        if ~isempty(s)
            v = 0; q = 1; g = 1; dp = 0; okn = 0;
            for m = 1 : numel(s)
                ch = s(m);
                if ch == '-'
                    g = -1;
                elseif ch == '.'
                    dp = 1;
                elseif ch >= '0' & ch <= '9'
                    okn = 1;
                    dg = ch - '0';
                    if dp == 0
                        v = v * 10 + dg;
                    else
                        q = q * 10;
                        v = v + dg / q;
                    end
                end
            end
            if okn == 1
                VAL(r, j - 2) = g * v;
            end
        end
    end
end
fclose(fid);
st = st(1:r); dt = dt(1:r);
prcp = VAL(1:r, 1); tavg = VAL(1:r, 2); tmax = VAL(1:r, 3); tmin = VAL(1:r, 4);
N = r;
fprintf('RD load rows=%d cols=6\n', N);

nmiss = [sum(isnan(prcp)) sum(isnan(tavg)) sum(isnan(tmax)) sum(isnan(tmin))];
fprintf('RD missing prcp=%d tavg=%d tmax=%d tmin=%d\n', nmiss(1), nmiss(2), nmiss(3), nmiss(4));
fprintf('RD range tavg=[%s %s] tmax=[%s %s]\n', num2str(min(tavg)), num2str(max(tavg)), ...
        num2str(min(tmax)), num2str(max(tmax)));
okmiss = min(nmiss);
assert(okmiss < N, '四个要素全缺，这份数据没法用');
oklo = min(tavg); okhi = max(tavg);
assert(okhi < 200, '日平均气温上界物理上不可能');
assert(oklo > -100, '日平均气温下界物理上不可能');

load_plugin('sqlite');
db = sqlite(dbf, 'create');
execute(db, 'DROP TABLE IF EXISTS daily');
execute(db, ['CREATE TABLE daily (station TEXT, obs_date DATE, prcp REAL, ' ...
             'tavg REAL, tmax REAL, tmin REAL)']);

D = struct();
D.station = cellstr(st);
D.obs_date = cellstr(dt);
D.prcp = prcp; D.tavg = tavg; D.tmax = tmax; D.tmin = tmin;
nrow = sqlwrite(db, 'daily', D);
fprintf('RD write rows=%d\n', nrow);
assert(nrow == N, '落库行数与源文件行数不一致');

q1 = ['SELECT COUNT(1) AS c, COUNT(tavg) AS v, AVG(tavg) AS m, ' ...
      'AVG((tavg-32)*5.0/9.0) AS mc FROM daily'];
fprintf('RDSQL cover %s\n', q1);
S1 = fetch(db, q1);
fprintf('RDQ cover c=%.17g v=%.17g m=%.17g mc=%.17g\n', ...
        double(S1.c(1)), double(S1.v(1)), double(S1.m(1)), double(S1.mc(1)));
q2 = 'SELECT COUNT(1) AS c FROM daily WHERE tavg >= 95';
fprintf('RDSQL hot95 %s\n', q2);
S2 = fetch(db, q2);
fprintf('RDQ hot95 c=%.17g\n', double(S2.c(1)));
q3 = 'SELECT MAX(tavg) AS h, MIN(tavg) AS l FROM daily';
fprintf('RDSQL extremes %s\n', q3);
S3 = fetch(db, q3);
fprintf('RDQ extremes h=%.17g l=%.17g%c', double(S3.h(1)), double(S3.l(1)), 10);
q4 = 'SELECT substr(obs_date,1,7) AS mo, COUNT(tavg) AS n, AVG(tavg) AS m FROM daily GROUP BY mo ORDER BY mo';
fprintf('RDSQL months %s\n', q4);
S4 = fetch(db, q4);
fprintf('RDQ months k=%.17g sum_n=%.17g\n', double(numel(S4.mo)), ...
        double(sum([S4.n])));
q5 = 'SELECT COUNT(1) AS c, SUM(prcp) AS s FROM daily WHERE prcp > 0';
fprintf('RDSQL wet %s\n', q5);
S5 = fetch(db, q5);
fprintf('RDQ wet c=%.17g s=%.17g\n', double(S5.c(1)), double(S5.s(1)));
q6 = 'SELECT COUNT(DISTINCT station) AS k FROM daily';
fprintf('RDSQL stations %s\n', q6);
S6 = fetch(db, q6);
fprintf('RDQ stations k=%.17g\n', double(S6.k(1)));

m_mean  = mean(tavg(~isnan(tavg)));
m_meanc = mean((tavg(~isnan(tavg)) - 32) * 5.0 / 9.0);
m_hot   = sum(tavg >= 95);
m_wet   = sum(prcp > 0);
m_wets  = sum(prcp(prcp > 0));
m_valid = sum(~isnan(tavg));
assert(abs(double(S1.m(1)) - m_mean)  < 1e-10, '年均温：SQL 与内存两种算法不一致');
assert(abs(double(S1.mc(1)) - m_meanc) < 1e-10, '年均温（摄氏）：SQL 与内存不一致');
assert(abs(double(S1.v(1)) - m_valid) < 1e-12, '有效观测数：SQL 与内存不一致');
assert(abs(double(S2.c(1)) - m_hot)  < 1e-12, '酷暑日数：SQL 与内存不一致');
assert(abs(double(S3.h(1)) - max(tavg)) < 1e-12, '最暖日：SQL 与内存不一致');
assert(abs(double(S3.l(1)) - min(tavg)) < 1e-12, '最冷日：SQL 与内存不一致');
assert(abs(double(S5.c(1)) - m_wet)  < 1e-12, '降水日数：SQL 与内存不一致');
assert(abs(double(S5.s(1)) - m_wets) < 1e-10, '降水总量：SQL 与内存不一致');
fprintf('RD cross checked=8\n');

B = sqlread(db, 'daily');
d_a = max(abs(B.tavg(:) - tavg(:)));
d_p = max(abs(B.prcp(:) - prcp(:)));
bad = find(isnan(B.tavg) ~= isnan(tavg));
bad2 = find(isnan(B.tmax) ~= isnan(tmax));
nb1 = numel(bad); nb2 = numel(bad2);
assert(nb1 == 0, 'tavg 的 NULL 位置与源数据不一致');
assert(nb2 == 0, 'tmax 的 NULL 位置与源数据不一致');
assert(d_a < 1e-12, '经库往返后 tavg 被改写');
assert(d_p < 1e-12, '经库往返后 prcp 被改写');
fprintf('RD roundtrip max_abs_diff=%.3e null_pos_mismatch=%d\n', ...
        max([d_a d_p 0]), numel(bad) + numel(bad2));

DT = fetch(db, 'SELECT obs_date FROM daily', 'ConvertDatetime', true);
col = DT.obs_date;
assert(strcmp(class(col), 'datetime'), 'DATE 声明列没有落地成内核 datetime');
DISP1 = strtrim(char(col(1)));
DISPN = strtrim(char(col(N)));
assert(strcmp(DISP1, [dt{1} ' 00:00:00']), 'DATE 首行回读显示串与「源串补时」不等');
assert(strcmp(DISPN, [dt{N} ' 00:00:00']), 'DATE 末行回读显示串与「源串补时」不等');
fprintf('RD datetime first=%s last=%s\n', DISP1, DISPN);

opts = databaseImportOptions(db, 'daily');
opts.SelectedVariableNames = {'obs_date', 'tavg'};
S7 = sqlread(db, 'daily', 'Options', opts);
assert(size(S7, 2) == 2, '选项路径没有把列收到两列');
assert(size(S7, 1) == N, '选项路径的行数与源不符');
fprintf('RD opts plain_tavg=%s sel_obs_date=%s sel_tavg=%s%c', class(B.tavg), class(S7.obs_date), class(S7.tavg), 10);
wantD1 = strtrim(char(S7.obs_date(1)));
assert(strcmp(wantD1, dt{1}), '选项路径首行的日期与源串不等');
execute(db, 'BEGIN');
execute(db, ['INSERT INTO daily VALUES (' Q 'X' Q ',' Q '1999-01-01' Q ',0,1,1,1)']);
T1 = fetch(db, 'SELECT COUNT(1) AS c FROM daily');
rollback(db);
T2 = fetch(db, 'SELECT COUNT(1) AS c FROM daily');
fprintf('RD tx in=%.17g out=%.17g\n', double(T1.c(1)), double(T2.c(1)));
assert(double(T2.c(1)) == N, '回滚之后行数没有回到原值');

close(db);
fprintf('REALDATA_OK rows=%d missing=%d hot95=%d wet=%d meanc=%.6f\n', ...
        N, sum(nmiss), m_hot, m_wet, m_meanc);
