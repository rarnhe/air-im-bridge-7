// ES5, evaluated by JavaScriptCore. Message text is data and never evaluated.
function configCommand(account, input, current) {
    "use strict";
    function object(x) { return x !== null && typeof x === "object" && !Array.isArray(x); }
    function string(x) { return typeof x === "string"; }
    function fits(x, max) {
        return string(x) && x.indexOf("\u0000") < 0 && encodeURIComponent(x).replace(/%../g, "_").length < max;
    }
    function fields(o, check) {
        return object(o) && Object.keys(o).every(function (key) { return check(key, o[key]); });
    }
    function entry(o) {
        return fields(o, function (k, v) {
            switch (k) {
            case "title": case "show_title": return typeof v === "boolean";
            case "font_size": return typeof v === "number" && isFinite(v) && v >= 0;
            case "font_name": return fits(v, 64);
            case "top_offset_ratio": return typeof v === "number" && v >= 0 && v <= 1;
            default: return false;
            }
        });
    }
    function banner(k, v) {
        if (k === "banner") return entry(v);
        return k === "apps" && fields(v, function (name, rule) {
            return (name === "*" || /^[A-Za-z0-9_-]+(\.[A-Za-z0-9_-]+)+$/.test(name)) &&
                   fits(name, 128) && entry(rule);
        }) && Object.keys(v).length <= 32;
    }
    function voice(k, v) {
        switch (k) {
        case "timeoutMs": case "timeout_ms":
            return typeof v === "number" && v > 0 && v <= 15000 && v === Math.floor(v);
        case "wakePrefixes": case "wake_prefixes":
            return Array.isArray(v) && v.every(function (s) { return string(s) && s.trim().length; });
        case "asrUrl": case "llmUrl": case "asr_url": case "llm_url":
            return string(v) && /^https?:\/\/[^\s/?#]+(?:[/?#]\S*)?$/i.test(v);
        case "asrApiKey": case "llmApiKey": case "asr_api_key": case "llm_api_key":
        case "apiKey": case "api_key": case "asrModel": case "llmModel": case "asr_model": case "llm_model":
            return string(v);
        default: return false;
        }
    }
    var validate = account === "config@airbanner7" ? banner :
                   account === "config@airvoice7" ? voice : null;
    if (!validate) return null;
    var invalid = {error:"配置格式错误，未修改。"};
    var patch, config;
    try { patch = JSON.parse(input); }
    catch (e) {
        if (/^\s*[\[{"\]]/.test(input)) return invalid;
        try { return object(JSON.parse(current)) ? {reply:current} : invalid; }
        catch (badFile) { return {error:"无法读取配置。"}; }
    }
    function merge(target, changes) {
        Object.keys(changes).forEach(function (k) {
            if (object(changes[k]) && object(target[k]) && Object.keys(changes[k]).length) {
                merge(target[k], changes[k]);
            } else target[k] = changes[k];
        });
    }
    try {
        if (!fields(patch, validate) || !Object.keys(patch).length) return invalid;
        config = JSON.parse(current);
        if (!object(config)) return invalid;
        merge(config, patch);
        return fields(config, validate) ? {write:JSON.stringify(config, null, 2)} : invalid;
    } catch (error) { return invalid; }
}
