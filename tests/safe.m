%SAFE 执行一段可能失败的准备代码，失败时打印 SETUP 行并返回 []。
%   为什么需要它：端到端脚本里如果某条「准备数据」的调用直接抛错，整个脚本会中断，
%   后面的用例一条也看不到（曾经发生过：一个未闭合的字符串常量让 40 条用例蒸发）。
%   准备失败要可见（打 SETUP-FAIL 行），但不能致命；真正的判决交给 chk_expr。
function v = safe(label, f)
try
    v = f();
catch e
    fprintf('SETUP-FAIL | %s | %s\n', label, strtrim(strrep(emsg(e), sprintf('\n'), ' ')));
    v = [];
end
end
