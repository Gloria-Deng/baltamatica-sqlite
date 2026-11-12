%CHK_EXPR 安全地求一个表达式：内核不支持的语法/索引只会让这一条判 FAIL，
%         不会中断整个测试脚本（否则一条写法不对就看不到后面的用例）。
%   chk_expr('用例名', @() 表达式)            非零/true 即通过
%   chk_expr('用例名', @() 实际值, 期望值)     isequal 比较
function varargout = chk_expr(name, f, want)
if nargin < 3
    haswant = false; want = [];
else
    haswant = true;
end
try
    v = f();
    if haswant
        ok = isequal(v, want);
        chk(name, ok, sprintf('实际=%s 期望=%s', disp_str(v), disp_str(want)));
    else
        chk(name, all(logical(v(:)) ~= 0), sprintf('实际=%s', disp_str(v)));
    end
catch e
    chk(name, false, sprintf('抛出异常：%s', emsg(e)));
end
end

function s = disp_str(v)
try
    if ischar(v) || isstring(v)
        s = char(v);
    elseif isnumeric(v) || islogical(v)
        s = num2str(v);
    else
        s = class(v);
    end
catch
    s = '?';
end
end
