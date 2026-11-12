%SAFE 执行可能失败的准备代码，失败时打印 SETUP 行并返回 []，不中断脚本。
%   准备失败须可见但非致命（曾有一次未闭合字符串常量让 40 条用例蒸发）；判决交 chk_expr。
function v = safe(label, f)
try
    v = f();
catch e
    fprintf('SETUP-FAIL | %s | %s\n', label, strtrim(strrep(emsg(e), sprintf('\n'), ' ')));
    v = [];
end
end
