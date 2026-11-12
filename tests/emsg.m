%EMSG 取异常文本。实测：北太天元 4.x 的 catch 变量直接就是消息字符串
%     （class(e) 为 'char'），而 MATLAB 风格代码常写成 e.message，
%     因此这里两种形态都吃，测试脚本只依赖本函数。
function s = emsg(e)
if ischar(e)
    s = e;
    return
end
if isstring(e)
    s = char(e);
    return
end
try
    if isstruct(e) && isfield(e, 'message')
        s = char(e.message);
        return
    end
catch
end
try
    s = char(e);
catch
    s = class(e);
end
end
