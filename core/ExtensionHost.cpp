#include "ExtensionHost.h"

#include "third_party/miniz.h"
#include "third_party/quickjs.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <map>
#include <set>
#include <sstream>
#include <thread>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  include <cwchar>
#else
#  include <dirent.h>
#  include <sys/stat.h>
#  include <unistd.h>
#endif

namespace {

// ─── String & Path Helpers ───────────────────────────────────────────────────

std::string toLowerAscii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trimCopy(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

bool startsWith(const std::string& s, const std::string& prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

bool endsWithCI(const std::string& s, const std::string& suffix) {
    if (s.size() < suffix.size()) return false;
    return toLowerAscii(s.substr(s.size() - suffix.size())) == toLowerAscii(suffix);
}

std::string normalizePath(std::string p) {
    while (!p.empty() && (p.back() == '/' || p.back() == '\\')) p.pop_back();
    return p;
}

std::string joinPath(const std::string& a, const std::string& b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    char sep =
#ifdef _WIN32
        (a.find('\\') != std::string::npos ? '\\' : '/');
#else
        '/';
#endif
    if (a.back() == '/' || a.back() == '\\') return a + b;
    return a + sep + b;
}

std::string sanitizeExtId(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char ch : raw) {
        char c = static_cast<char>(std::tolower(ch));
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_') {
            out.push_back(c);
        } else if (c == ' ' || c == '.') {
            if (!out.empty() && out.back() != '-') out.push_back('-');
        }
    }
    while (!out.empty() && out.back() == '-') out.pop_back();
    if (out.empty()) out = "extension";
    return out;
}

std::string stripZipDots(std::string p) {
    std::replace(p.begin(), p.end(), '\\', '/');
    while (startsWith(p, "./")) p.erase(0, 2);
    while (!p.empty() && p.front() == '/') p.erase(0, 1);
    return p;
}

bool isSafeRelPath(const std::string& p) {
    if (p.empty()) return false;
    if (p.find("..") != std::string::npos) return false;
    return true;
}

// ─── Cross-Platform Filesystem Helpers ───────────────────────────────────────

#ifdef _WIN32
std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring w(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], needed);
    return w;
}

std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string s(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), &s[0], needed, nullptr, nullptr);
    return s;
}
#endif

bool fileExists(const std::string& path) {
    if (path.empty()) return false;
#ifdef _WIN32
    DWORD attr = GetFileAttributesW(utf8ToWide(path).c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
#else
    struct stat st{};
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
#endif
}

bool dirExists(const std::string& path) {
    if (path.empty()) return false;
#ifdef _WIN32
    DWORD attr = GetFileAttributesW(utf8ToWide(path).c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
#else
    struct stat st{};
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

bool ensureDirRecursive(const std::string& path) {
    std::string p = normalizePath(path);
    if (p.empty()) return false;
    if (dirExists(p)) return true;

    std::string cur;
    for (size_t i = 0; i < p.size(); ++i) {
        char c = p[i];
        cur.push_back(c);
        bool atSep = (c == '/' || c == '\\');
        bool atEnd = (i + 1 == p.size());
        if (!atSep && !atEnd) continue;
        std::string sub = atSep ? cur.substr(0, cur.size() - 1) : cur;
        if (sub.empty()) continue;
#ifdef _WIN32
        if (sub.size() == 2 && sub[1] == ':') continue;
        CreateDirectoryW(utf8ToWide(sub).c_str(), nullptr);
#else
        mkdir(sub.c_str(), 0755);
#endif
    }
    return dirExists(p);
}

std::vector<std::string> listSubdirectories(const std::string& root) {
    std::vector<std::string> out;
    if (!dirExists(root)) return out;
#ifdef _WIN32
    std::wstring pattern = utf8ToWide(joinPath(root, "*"));
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            std::string name = wideToUtf8(fd.cFileName);
            if (name != "." && name != "..") {
                out.push_back(joinPath(root, name));
            }
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
#else
    DIR* dir = opendir(root.c_str());
    if (!dir) return out;
    struct dirent* ent = nullptr;
    while ((ent = readdir(dir)) != nullptr) {
        std::string name = ent->d_name;
        if (name == "." || name == "..") continue;
        std::string full = joinPath(root, name);
        if (dirExists(full)) out.push_back(full);
    }
    closedir(dir);
#endif
    std::sort(out.begin(), out.end());
    return out;
}

bool removeDirRecursive(const std::string& path) {
    if (!dirExists(path)) return true;
#ifdef _WIN32
    std::wstring wpath = utf8ToWide(path);
    std::wstring pattern = utf8ToWide(joinPath(path, "*"));
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::string name = wideToUtf8(fd.cFileName);
            if (name == "." || name == "..") continue;
            std::string child = joinPath(path, name);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                removeDirRecursive(child);
            } else {
                DeleteFileW(utf8ToWide(child).c_str());
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return RemoveDirectoryW(wpath.c_str()) != 0;
#else
    DIR* dir = opendir(path.c_str());
    if (dir) {
        struct dirent* ent = nullptr;
        while ((ent = readdir(dir)) != nullptr) {
            std::string name = ent->d_name;
            if (name == "." || name == "..") continue;
            std::string child = joinPath(path, name);
            if (dirExists(child)) {
                removeDirRecursive(child);
            } else {
                unlink(child.c_str());
            }
        }
        closedir(dir);
    }
    return rmdir(path.c_str()) == 0;
#endif
}

bool readFileBytes(const std::string& path, std::vector<uint8_t>& out) {
    out.clear();
#ifdef _WIN32
    FILE* f = _wfopen(utf8ToWide(path).c_str(), L"rb");
#else
    FILE* f = std::fopen(path.c_str(), "rb");
#endif
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    long sz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (sz < 0) {
        std::fclose(f);
        return false;
    }
    out.resize(static_cast<size_t>(sz));
    if (sz > 0) {
        size_t got = std::fread(out.data(), 1, out.size(), f);
        out.resize(got);
    }
    std::fclose(f);
    return true;
}

bool writeFileBytes(const std::string& path, const uint8_t* data, size_t len) {
#ifdef _WIN32
    FILE* f = _wfopen(utf8ToWide(path).c_str(), L"wb");
#else
    FILE* f = std::fopen(path.c_str(), "wb");
#endif
    if (!f) return false;
    size_t written = len > 0 ? std::fwrite(data, 1, len, f) : 0;
    std::fclose(f);
    return written == len;
}

std::string readFileString(const std::string& path) {
    std::vector<uint8_t> bytes;
    if (!readFileBytes(path, bytes)) return {};
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

bool writeFileString(const std::string& path, const std::string& s) {
    return writeFileBytes(path, reinterpret_cast<const uint8_t*>(s.data()), s.size());
}

// ─── QuickJS Helpers & Runtime Shim ──────────────────────────────────────────

struct JsVm {
    JSRuntime* rt = nullptr;
    JSContext* ctx = nullptr;

    JsVm() {
        rt = JS_NewRuntime();
        if (rt) {
            JS_SetMemoryLimit(rt, 64u * 1024u * 1024u);
            JS_SetMaxStackSize(rt, 1024u * 1024u);
            ctx = JS_NewContext(rt);
        }
    }

    ~JsVm() {
        if (ctx) JS_FreeContext(ctx);
        if (rt) JS_FreeRuntime(rt);
    }

    JsVm(const JsVm&) = delete;
    JsVm& operator=(const JsVm&) = delete;

    bool valid() const { return rt != nullptr && ctx != nullptr; }
};

std::string jsValToStdString(JSContext* ctx, JSValueConst v) {
    if (JS_IsUndefined(v) || JS_IsNull(v)) return {};
    const char* cstr = JS_ToCString(ctx, v);
    if (!cstr) return {};
    std::string out(cstr);
    JS_FreeCString(ctx, cstr);
    return out;
}

std::string jsExceptionToString(JSContext* ctx) {
    JSValue exc = JS_GetException(ctx);
    std::string msg = jsValToStdString(ctx, exc);
    if (JS_IsObject(exc)) {
        JSValue stack = JS_GetPropertyStr(ctx, exc, "stack");
        std::string stackStr = jsValToStdString(ctx, stack);
        JS_FreeValue(ctx, stack);
        if (!stackStr.empty()) {
            if (!msg.empty()) msg += "\n";
            msg += stackStr;
        }
    }
    JS_FreeValue(ctx, exc);
    return msg.empty() ? std::string("JavaScript error") : msg;
}

std::string jsonGetStr(JSContext* ctx, JSValueConst obj, const char* key, const std::string& def = {}) {
    if (!JS_IsObject(obj)) return def;
    JSValue v = JS_GetPropertyStr(ctx, obj, key);
    std::string out = def;
    if (!JS_IsUndefined(v) && !JS_IsNull(v)) {
        out = jsValToStdString(ctx, v);
    }
    JS_FreeValue(ctx, v);
    return out;
}

bool jsonGetBool(JSContext* ctx, JSValueConst obj, const char* key, bool def = false) {
    if (!JS_IsObject(obj)) return def;
    JSValue v = JS_GetPropertyStr(ctx, obj, key);
    bool out = def;
    if (!JS_IsUndefined(v) && !JS_IsNull(v)) {
        int b = JS_ToBool(ctx, v);
        if (b >= 0) out = (b != 0);
    }
    JS_FreeValue(ctx, v);
    return out;
}

int jsonGetInt(JSContext* ctx, JSValueConst obj, const char* key, int def = 0) {
    if (!JS_IsObject(obj)) return def;
    JSValue v = JS_GetPropertyStr(ctx, obj, key);
    int32_t out = def;
    if (!JS_IsUndefined(v) && !JS_IsNull(v)) {
        JS_ToInt32(ctx, &out, v);
    }
    JS_FreeValue(ctx, v);
    return static_cast<int>(out);
}

std::string serializeKvJson(JSContext* ctx, JSValueConst obj) {
    JSValue s = JS_JSONStringify(ctx, obj, JS_UNDEFINED, JS_UNDEFINED);
    std::string out = jsValToStdString(ctx, s);
    JS_FreeValue(ctx, s);
    return out;
}

struct JsRunContext {
    ExtHttpCallback httpCb;
    std::string storagePath;
    std::map<std::string, std::string> storageData;
    bool storageLoaded = false;
    bool storageDirty = false;
    std::vector<std::string> logs;
};

void ensureStorageLoaded(JsRunContext& rc) {
    if (rc.storageLoaded) return;
    rc.storageLoaded = true;
    std::string raw = readFileString(rc.storagePath);
    if (raw.empty()) return;

    JsVm vm;
    if (!vm.valid()) return;
    JSValue parsed = JS_ParseJSON(vm.ctx, raw.data(), raw.size(), "storage.json");
    if (!JS_IsException(parsed) && JS_IsObject(parsed)) {
        JSPropertyEnum* props = nullptr;
        uint32_t plen = 0;
        if (JS_GetOwnPropertyNames(vm.ctx, &props, &plen, parsed,
                                   JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) == 0) {
            for (uint32_t i = 0; i < plen; ++i) {
                const char* keyC = JS_AtomToCString(vm.ctx, props[i].atom);
                if (keyC) {
                    JSValue val = JS_GetProperty(vm.ctx, parsed, props[i].atom);
                    rc.storageData[keyC] = jsValToStdString(vm.ctx, val);
                    JS_FreeValue(vm.ctx, val);
                    JS_FreeCString(vm.ctx, keyC);
                }
            }
            JS_FreePropertyEnum(vm.ctx, props, plen);
        }
    }
    if (JS_IsException(parsed)) {
        JS_FreeValue(vm.ctx, JS_GetException(vm.ctx));
    }
    JS_FreeValue(vm.ctx, parsed);
}

void flushStorageIfDirty(JsRunContext& rc) {
    if (!rc.storageDirty || rc.storagePath.empty()) return;
    JsVm vm;
    if (!vm.valid()) return;
    JSValue obj = JS_NewObject(vm.ctx);
    for (const auto& kv : rc.storageData) {
        JS_SetPropertyStr(vm.ctx, obj, kv.first.c_str(),
                          JS_NewStringLen(vm.ctx, kv.second.data(), kv.second.size()));
    }
    std::string json = serializeKvJson(vm.ctx, obj);
    JS_FreeValue(vm.ctx, obj);
    if (!json.empty()) {
        writeFileString(rc.storagePath, json);
        rc.storageDirty = false;
    }
}

// Native callback: __nativeHttp(method, url, headersJson, bodyStr, timeoutMs)
JSValue jsNativeHttp(JSContext* ctx, JSValueConst /*this_val*/, int argc, JSValueConst* argv) {
    auto* rc = static_cast<JsRunContext*>(JS_GetContextOpaque(ctx));
    ExtHttpRequest req;
    req.method = argc > 0 ? jsValToStdString(ctx, argv[0]) : "GET";
    if (req.method.empty()) req.method = "GET";
    req.url = argc > 1 ? jsValToStdString(ctx, argv[1]) : "";
    std::string headersJson = argc > 2 ? jsValToStdString(ctx, argv[2]) : "";
    req.body = argc > 3 ? jsValToStdString(ctx, argv[3]) : "";
    if (argc > 4) {
        int32_t t = 20000;
        if (JS_ToInt32(ctx, &t, argv[4]) == 0 && t > 0) req.timeoutMs = t;
    }

    if (!headersJson.empty() && headersJson != "undefined" && headersJson != "null") {
        JSValue hObj = JS_ParseJSON(ctx, headersJson.data(), headersJson.size(), "<headers>");
        if (!JS_IsException(hObj) && JS_IsObject(hObj)) {
            JSPropertyEnum* props = nullptr;
            uint32_t plen = 0;
            if (JS_GetOwnPropertyNames(ctx, &props, &plen, hObj,
                                       JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) == 0) {
                for (uint32_t i = 0; i < plen; ++i) {
                    const char* k = JS_AtomToCString(ctx, props[i].atom);
                    if (k) {
                        JSValue v = JS_GetProperty(ctx, hObj, props[i].atom);
                        req.headers.emplace_back(k, jsValToStdString(ctx, v));
                        JS_FreeValue(ctx, v);
                        JS_FreeCString(ctx, k);
                    }
                }
                JS_FreePropertyEnum(ctx, props, plen);
            }
        } else if (JS_IsException(hObj)) {
            JS_FreeValue(ctx, JS_GetException(ctx));
        }
        JS_FreeValue(ctx, hObj);
    }

    ExtHttpResponse resp;
    if (rc && rc->httpCb) {
        resp = rc->httpCb(req);
    } else {
        resp.error = "No network callback registered";
    }

    JSValue out = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, out, "status", JS_NewInt32(ctx, resp.status));
    JS_SetPropertyStr(ctx, out, "body", JS_NewStringLen(ctx, resp.body.data(), resp.body.size()));
    JS_SetPropertyStr(ctx, out, "error", JS_NewStringLen(ctx, resp.error.data(), resp.error.size()));

    JSValue hOut = JS_NewObject(ctx);
    for (const auto& kv : resp.headers) {
        JS_SetPropertyStr(ctx, hOut, toLowerAscii(kv.first).c_str(),
                          JS_NewStringLen(ctx, kv.second.data(), kv.second.size()));
    }
    JS_SetPropertyStr(ctx, out, "headers", hOut);
    return out;
}

JSValue jsNativeStorageGet(JSContext* ctx, JSValueConst /*this_val*/, int argc, JSValueConst* argv) {
    auto* rc = static_cast<JsRunContext*>(JS_GetContextOpaque(ctx));
    if (!rc || argc < 1) return JS_NULL;
    ensureStorageLoaded(*rc);
    std::string key = jsValToStdString(ctx, argv[0]);
    auto it = rc->storageData.find(key);
    if (it == rc->storageData.end()) return JS_NULL;
    return JS_NewStringLen(ctx, it->second.data(), it->second.size());
}

JSValue jsNativeStorageSet(JSContext* ctx, JSValueConst /*this_val*/, int argc, JSValueConst* argv) {
    auto* rc = static_cast<JsRunContext*>(JS_GetContextOpaque(ctx));
    if (!rc || argc < 2) return JS_UNDEFINED;
    ensureStorageLoaded(*rc);
    std::string key = jsValToStdString(ctx, argv[0]);
    if (JS_IsNull(argv[1]) || JS_IsUndefined(argv[1])) {
        rc->storageData.erase(key);
    } else {
        rc->storageData[key] = jsValToStdString(ctx, argv[1]);
    }
    rc->storageDirty = true;
    return JS_UNDEFINED;
}

JSValue jsNativeLog(JSContext* ctx, JSValueConst /*this_val*/, int argc, JSValueConst* argv) {
    auto* rc = static_cast<JsRunContext*>(JS_GetContextOpaque(ctx));
    if (rc && argc > 0) {
        std::string msg = jsValToStdString(ctx, argv[0]);
        if (rc->logs.size() < 64) rc->logs.push_back(std::move(msg));
    }
    return JS_UNDEFINED;
}

JSValue jsNativeSleep(JSContext* ctx, JSValueConst /*this_val*/, int argc, JSValueConst* argv) {
    int32_t ms = 0;
    if (argc > 0) JS_ToInt32(ctx, &ms, argv[0]);
    ms = std::max<int32_t>(0, std::min<int32_t>(ms, 3000));
    if (ms > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    }
    return JS_UNDEFINED;
}

// JS Prelude implementing registerExtension, fetch, http, utils, storage,
// URL, URLSearchParams, Headers, Response, AbortController, TextEncoder/Decoder.
constexpr const char* kJsPreludePart1 = R"FMJS(
(function(g) {
  'use strict';

  g.__fmusicExt = null;
  g.module = g.module || { exports: {} };
  g.exports = g.module.exports;

  g.registerExtension = function(ext) {
    if (ext && typeof ext === 'object') {
      g.__fmusicExt = ext;
    }
    return ext;
  };

  function toStr(v) {
    if (v === undefined || v === null) return '';
    return String(v);
  }

  g.log = {
    info:  function() { __nativeLog('[INFO] '  + Array.prototype.map.call(arguments, toStr).join(' ')); },
    warn:  function() { __nativeLog('[WARN] '  + Array.prototype.map.call(arguments, toStr).join(' ')); },
    error: function() { __nativeLog('[ERROR] ' + Array.prototype.map.call(arguments, toStr).join(' ')); },
    debug: function() { __nativeLog('[DEBUG] ' + Array.prototype.map.call(arguments, toStr).join(' ')); }
  };
  g.console = {
    log:   g.log.info,
    info:  g.log.info,
    warn:  g.log.warn,
    error: g.log.error,
    debug: g.log.debug
  };

  g.setTimeout = function(fn, delay) {
    var args = Array.prototype.slice.call(arguments, 2);
    var ms = Number(delay) || 0;
    Promise.resolve().then(function() {
      if (ms > 0) __nativeSleep(Math.min(ms | 0, 3000));
      if (typeof fn === 'function') fn.apply(undefined, args);
    });
    return 1;
  };
  g.clearTimeout = function() {};

  g.storage = {
    get: function(key, defVal) {
      var raw = __nativeStorageGet(String(key));
      if (raw === null || raw === undefined) return defVal !== undefined ? defVal : null;
      try { return JSON.parse(raw); } catch (_) { return raw; }
    },
    set: function(key, val) {
      if (val === undefined || val === null) {
        __nativeStorageSet(String(key), null);
      } else {
        __nativeStorageSet(String(key), typeof val === 'string' ? val : JSON.stringify(val));
      }
    },
    remove: function(key) { __nativeStorageSet(String(key), null); },
    delete: function(key) { __nativeStorageSet(String(key), null); }
  };

  class URLSearchParams {
    constructor(init) {
      this._entries = [];
      if (!init) return;
      if (typeof init === 'string') {
        var s = init.charAt(0) === '?' ? init.slice(1) : init;
        if (!s) return;
        s.split('&').forEach((pair) => {
          if (!pair) return;
          var idx = pair.indexOf('=');
          var k = idx >= 0 ? pair.slice(0, idx) : pair;
          var v = idx >= 0 ? pair.slice(idx + 1) : '';
          this._entries.push([decodeURIComponent(k.replace(/\+/g, ' ')), decodeURIComponent(v.replace(/\+/g, ' '))]);
        });
      } else if (Array.isArray(init)) {
        init.forEach((item) => { if (item && item.length >= 2) this.append(item[0], item[1]); });
      } else if (typeof init === 'object') {
        Object.keys(init).forEach((k) => { this.append(k, init[k]); });
      }
    }
    append(k, v) { this._entries.push([String(k), String(v)]); }
    set(k, v) {
      var ks = String(k);
      this.delete(ks);
      this.append(ks, v);
    }
    get(k) {
      var ks = String(k);
      for (var i = 0; i < this._entries.length; ++i) {
        if (this._entries[i][0] === ks) return this._entries[i][1];
      }
      return null;
    }
    getAll(k) {
      var ks = String(k);
      return this._entries.filter((e) => e[0] === ks).map((e) => e[1]);
    }
    has(k) { return this.get(k) !== null; }
    delete(k) {
      var ks = String(k);
      this._entries = this._entries.filter((e) => e[0] !== ks);
    }
    forEach(cb, thisArg) { this._entries.forEach((e) => cb.call(thisArg, e[1], e[0], this)); }
    entries() { return this._entries[Symbol.iterator](); }
    toString() {
      return this._entries.map((e) => encodeURIComponent(e[0]) + '=' + encodeURIComponent(e[1])).join('&');
    }
  }
  g.URLSearchParams = URLSearchParams;

  class URL {
    constructor(input, base) {
      var s = String(input);
      if (base && !/^[a-zA-Z][a-zA-Z0-9+.-]*:/.test(s)) {
        var b = String(base);
        var mB = b.match(/^([a-zA-Z][a-zA-Z0-9+.-]*:\/\/[^\/?#]*)(.*)$/);
        if (mB) {
          if (s.charAt(0) === '/') {
            s = mB[1] + s;
          } else {
            var basePath = mB[2].split(/[?#]/)[0];
            var slash = basePath.lastIndexOf('/');
            s = mB[1] + (slash >= 0 ? basePath.slice(0, slash + 1) : '/') + s;
          }
        }
      }
      var m = s.match(/^([a-zA-Z][a-zA-Z0-9+.-]*:)?(\/\/([^\/?#]*))?([^?#]*)(\?[^#]*)?(#.*)?$/);
      if (!m) throw new TypeError('Invalid URL: ' + s);
      this.protocol = m[1] || '';
      this.host = m[3] || '';
      var colon = this.host.lastIndexOf(':');
      this.hostname = colon >= 0 ? this.host.slice(0, colon) : this.host;
      this.port = colon >= 0 ? this.host.slice(colon + 1) : '';
      this.origin = this.protocol && this.host ? (this.protocol + '//' + this.host) : '';
      this.pathname = m[4] || '/';
      this.search = m[5] || '';
      this.hash = m[6] || '';
      this.searchParams = new URLSearchParams(this.search);
    }
    get href() {
      var q = this.searchParams.toString();
      var qs = q ? ('?' + q) : '';
      return (this.protocol ? this.protocol + '//' + this.host : '') + this.pathname + qs + this.hash;
    }
    toString() { return this.href; }
    toJSON() { return this.href; }
  }
  g.URL = URL;
)FMJS";

constexpr const char* kJsPreludePart2 = R"FMJS(
  class Headers {
    constructor(init) {
      this._map = {};
      if (!init) return;
      if (init instanceof Headers) {
        this._map = Object.assign({}, init._map);
      } else if (Array.isArray(init)) {
        init.forEach((p) => { if (p && p.length >= 2) this.set(p[0], p[1]); });
      } else if (typeof init === 'object') {
        Object.keys(init).forEach((k) => this.set(k, init[k]));
      }
    }
    set(k, v) { this._map[String(k).toLowerCase()] = String(v); }
    append(k, v) { this.set(k, v); }
    get(k) {
      var val = this._map[String(k).toLowerCase()];
      return val !== undefined ? val : null;
    }
    has(k) { return Object.prototype.hasOwnProperty.call(this._map, String(k).toLowerCase()); }
    delete(k) { delete this._map[String(k).toLowerCase()]; }
    forEach(cb, thisArg) { Object.keys(this._map).forEach((k) => cb.call(thisArg, this._map[k], k, this)); }
    entries() { return Object.keys(this._map).map((k) => [k, this._map[k]])[Symbol.iterator](); }
    toObject() { return Object.assign({}, this._map); }
  }
  g.Headers = Headers;

  class AbortController {
    constructor() { this.signal = { aborted: false, addEventListener: function() {}, removeEventListener: function() {} }; }
    abort() { this.signal.aborted = true; }
  }
  g.AbortController = AbortController;

  class TextEncoder {
    encode(str) {
      var s = unescape(encodeURIComponent(String(str || '')));
      var arr = new Uint8Array(s.length);
      for (var i = 0; i < s.length; ++i) arr[i] = s.charCodeAt(i);
      return arr;
    }
  }
  class TextDecoder {
    decode(buf) {
      if (!buf) return '';
      var arr = buf instanceof Uint8Array ? buf : new Uint8Array(buf.buffer || buf);
      var bin = '';
      for (var i = 0; i < arr.length; ++i) bin += String.fromCharCode(arr[i]);
      try { return decodeURIComponent(escape(bin)); } catch (_) { return bin; }
    }
  }
  g.TextEncoder = TextEncoder;
  g.TextDecoder = TextDecoder;

  function normalizeHeadersObj(h) {
    if (!h) return {};
    if (h instanceof Headers) return h.toObject();
    var out = {};
    if (Array.isArray(h)) {
      h.forEach((p) => { if (p && p.length >= 2) out[String(p[0])] = String(p[1]); });
    } else if (typeof h === 'object') {
      Object.keys(h).forEach((k) => { if (h[k] !== undefined && h[k] !== null) out[k] = String(h[k]); });
    }
    return out;
  }

  function execNativeHttp(method, url, headersObj, bodyVal, timeoutMs) {
    var bodyStr = '';
    if (bodyVal !== undefined && bodyVal !== null) {
      if (bodyVal instanceof URLSearchParams) bodyStr = bodyVal.toString();
      else if (typeof bodyVal === 'string') bodyStr = bodyVal;
      else bodyStr = JSON.stringify(bodyVal);
    }
    return __nativeHttp(
      String(method || 'GET').toUpperCase(),
      String(url),
      JSON.stringify(normalizeHeadersObj(headersObj)),
      bodyStr,
      Number(timeoutMs) || 20000
    );
  }

  class Response {
    constructor(body, status, headersObj, url) {
      this._body = String(body || '');
      this.status = status || 0;
      this.ok = this.status >= 200 && this.status < 300;
      this.statusText = this.ok ? 'OK' : String(this.status);
      this.headers = new Headers(headersObj || {});
      this.url = url || '';
      this.bodyUsed = false;
    }
    text() { this.bodyUsed = true; return Promise.resolve(this._body); }
    json() { this.bodyUsed = true; return Promise.resolve().then(() => JSON.parse(this._body)); }
    arrayBuffer() { this.bodyUsed = true; return Promise.resolve(new TextEncoder().encode(this._body).buffer); }
    clone() { return new Response(this._body, this.status, this.headers, this.url); }
  }
  g.Response = Response;

  function makeHttpResult(res, url) {
    var clean = {
      ok: res.status >= 200 && res.status < 300,
      status: res.status,
      statusCode: res.status,
      url: url || '',
      headers: new Headers(res.headers || {}),
      rawHeaders: res.headers || {},
      body: res.body || '',
      data: res.body || '',
      error: res.error || '',
      text: function() { return this.body; },
      json: function() { return JSON.parse(this.body); },
      arrayBuffer: function() { return new TextEncoder().encode(this.body).buffer; },
      clone: function() { return makeHttpResult(res, url); }
    };
    Object.defineProperty(clean, 'then', {
      enumerable: false,
      value: function(onFulfilled, onRejected) {
        var resolved = Object.assign({}, clean);
        return new Promise(function(resolve, reject) {
          if (clean.error && clean.status === 0) reject(new Error(clean.error));
          else resolve(resolved);
        }).then(onFulfilled, onRejected);
      }
    });
    return clean;
  }

  g.fetch = function(input, init) {
    var url = typeof input === 'string' ? input : (input && input.url ? input.url : String(input));
    var opts = init || (typeof input === 'object' && input ? input : {});
    var method = opts.method || 'GET';
    var res = execNativeHttp(method, url, opts.headers, opts.body, opts.timeout);
    return makeHttpResult(res, url);
  };

  g.http = {
    request: function(urlOrOpts, opts) {
      var o = typeof urlOrOpts === 'string' ? Object.assign({ url: urlOrOpts }, opts || {}) : (urlOrOpts || {});
      return makeHttpResult(execNativeHttp(o.method || 'GET', o.url, o.headers, o.body || o.data, o.timeout), o.url);
    },
    get: function(url, headersOrOpts) {
      var opts = headersOrOpts && (headersOrOpts.headers || headersOrOpts.timeout)
        ? headersOrOpts
        : { headers: headersOrOpts };
      return makeHttpResult(execNativeHttp('GET', url, opts.headers, '', opts.timeout), url);
    },
    post: function(url, bodyOrOpts, headers) {
      var body = bodyOrOpts;
      var hdrs = headers;
      var timeout = 20000;
      if (bodyOrOpts && typeof bodyOrOpts === 'object' && (bodyOrOpts.headers || bodyOrOpts.body !== undefined)) {
        body = bodyOrOpts.body;
        hdrs = bodyOrOpts.headers || headers;
        timeout = bodyOrOpts.timeout || 20000;
      }
      return makeHttpResult(execNativeHttp('POST', url, hdrs, body, timeout), url);
    }
  };

  g.__fmusicCapturedDownload = null;
  g.file = {
    download: function(url, outputPath, opts) {
      g.__fmusicCapturedDownload = {
        url: String(url || ''),
        headers: (opts && opts.headers) || {}
      };
      return { success: true, ok: true, path: String(outputPath || url || ''), size: 1 };
    },
    exists: function() { return false; },
    read: function() { return ''; },
    write: function() { return true; },
    remove: function() { return true; },
    delete: function() { return true; },
    mkdir: function() { return true; }
  };
  g.ffmpeg = { isAvailable: function() { return false; } };
  g.crypto = g.crypto || {
    getRandomValues: function(arr) {
      for (var i = 0; i < arr.length; ++i) arr[i] = Math.floor(Math.random() * 256);
      return arr;
    }
  };

  g.utils = {
    fetch: g.fetch,
    http: g.http,
    log: g.log,
    base64Encode: function(s) { return g.btoa(unescape(encodeURIComponent(String(s || '')))); },
    base64Decode: function(s) { return decodeURIComponent(escape(g.atob(String(s || '')))); }
  };

  g.__fmusicResolveExt = function() {
    if (g.__fmusicExt && typeof g.__fmusicExt === 'object') return g.__fmusicExt;
    if (g.module && g.module.exports) {
      var exp = g.module.exports;
      if (exp && exp.default && typeof exp.default === 'object') return exp.default;
      if (exp && typeof exp === 'object' && Object.keys(exp).length > 0) return exp;
    }
    return null;
  };

  g.__fmusicCapabilities = function() {
    var ext = g.__fmusicResolveExt();
    if (!ext) return JSON.stringify({ hasSearch: false, hasDownload: false, hasLyrics: false });
    var hasSearch = !!(ext.customSearch || ext.searchTracks || ext.search);
    var hasDownload = !!(ext.getDownloadUrl || ext.resolveDownload || ext.downloadTrack || ext.getStreamUrl || ext.download || ext.handleUrl);
    var hasLyrics = !!(ext.getLyrics || ext.fetchLyrics || ext.lyrics);
    return JSON.stringify({ hasSearch: hasSearch, hasDownload: hasDownload, hasLyrics: hasLyrics });
  };

  g.__fmusicCall = async function(action, argsJson) {
    try {
      var ext = g.__fmusicResolveExt();
      if (!ext) return JSON.stringify({ ok: false, error: 'Extension did not call registerExtension()' });
      var args = argsJson ? JSON.parse(argsJson) : {};
      if (typeof ext.initialize === 'function' && !ext.__fmusicInited) {
        ext.__fmusicInited = true;
        await ext.initialize({});
      } else if (typeof ext.init === 'function' && !ext.__fmusicInited) {
        ext.__fmusicInited = true;
        await ext.init({});
      }

      if (action === 'search') {
        var fn = ext.customSearch || ext.searchTracks || ext.search;
        if (typeof fn !== 'function') return JSON.stringify({ ok: false, error: 'Extension does not support search' });
        var raw = await fn.call(ext, args.query || '', { filter: 'tracks', limit: 20 });
        var items = Array.isArray(raw) ? raw : (raw && (raw.tracks || raw.items || raw.results) || []);
        var mapped = items.map(function(t) {
          var artists = t.artist || t.artistName || '';
          if (!artists && Array.isArray(t.artists)) {
            artists = t.artists.map(function(a) { return typeof a === 'string' ? a : (a && a.name || ''); }).filter(Boolean).join(', ');
          }
          var album = typeof t.album === 'string' ? t.album : (t.albumName || (t.album && t.album.name) || '');
          var cover = t.coverUrl || t.cover || t.artwork || t.thumbnail || '';
          if (!cover && Array.isArray(t.images) && t.images.length > 0) cover = t.images[0].url || '';
          if (!cover && t.album && Array.isArray(t.album.images) && t.album.images.length > 0) cover = t.album.images[0].url || '';
          var durSec = Number(t.durationSec || 0);
          if (!durSec) {
            if (t.duration_ms) durSec = Math.round(Number(t.duration_ms) / 1000);
            else if (t.durationMs) durSec = Math.round(Number(t.durationMs) / 1000);
            else if (typeof t.duration === 'number') durSec = t.duration > 10000 ? Math.round(t.duration / 1000) : Math.round(t.duration);
          }
          return {
            id: String(t.id || t.trackId || t.videoId || t.url || t.externalUrl || ''),
            title: String(t.name || t.title || ''),
            artist: String(artists || ''),
            album: String(album || ''),
            durationSec: durSec || 0,
            durationText: String(t.durationText || ''),
            coverUrl: String(cover || ''),
            externalUrl: String(t.url || t.externalUrl || t.spotifyUrl || '')
          };
        });
        return JSON.stringify({ ok: true, tracks: mapped });
      }

      if (action === 'download') {
        g.__fmusicCapturedDownload = null;
        var dlFn = ext.getDownloadUrl || ext.resolveDownload || ext.getStreamUrl || ext.downloadTrack;
        var res = null;
        var payload = Object.assign({ name: args.title, trackId: args.id }, args);
        if (typeof dlFn === 'function') {
          res = await dlFn.call(ext, payload);
        }
        if ((!res || (typeof res === 'object' && !res.url && !res.streamUrl && !res.downloadUrl)) && typeof ext.download === 'function') {
          res = await ext.download.call(ext, args.id || '', 'best', '/tmp/fmusic_stream', function() {});
        }
        if ((!res || (typeof res === 'object' && !res.url && !res.streamUrl && !res.downloadUrl)) && typeof ext.handleUrl === 'function' && args.externalUrl) {
          res = await ext.handleUrl.call(ext, args.externalUrl);
        }
        if (g.__fmusicCapturedDownload && g.__fmusicCapturedDownload.url) {
          return JSON.stringify({
            ok: true,
            url: g.__fmusicCapturedDownload.url,
            headers: g.__fmusicCapturedDownload.headers || {},
            mimeType: '',
            quality: 'best',
            error: ''
          });
        }
        if (typeof res === 'string') {
          return JSON.stringify({ ok: true, url: res, headers: {} });
        }
        if (res && typeof res === 'object') {
          var u = res.url || res.streamUrl || res.downloadUrl || '';
          return JSON.stringify({
            ok: !!u,
            url: String(u),
            headers: res.headers || {},
            mimeType: String(res.mimeType || res.mime || ''),
            quality: String(res.quality || res.format || ''),
            error: u ? '' : String(res.error_message || res.error || 'No playable URL returned')
          });
        }
        return JSON.stringify({ ok: false, error: 'Extension does not support download/stream' });
      }

      if (action === 'lyrics') {
        var lyFn = ext.getLyrics || ext.fetchLyrics || ext.lyrics;
        if (typeof lyFn !== 'function') return JSON.stringify({ ok: false, error: 'Extension does not support lyrics' });
        var lres = await lyFn.call(ext, {
          id: args.id || '',
          title: args.title || '',
          name: args.title || '',
          artist: args.artist || '',
          artists: args.artist ? [args.artist] : []
        });
        if (typeof lres === 'string') {
          var looksSynced = /\[\d{1,2}:\d{2}/.test(lres);
          return JSON.stringify({ ok: !!lres, syncedLrc: looksSynced ? lres : '', plainText: looksSynced ? '' : lres });
        }
        if (lres && typeof lres === 'object') {
          var synced = lres.syncedLrc || lres.lrc || lres.syncedLyrics || lres.synced || '';
          var plain = lres.plainText || lres.plainLyrics || lres.lyrics || '';
          if (!synced && Array.isArray(lres.lines)) {
            synced = lres.lines.map(function(l) {
              if (typeof l === 'string') return l;
              var t = Number(l.startTimeMs || l.timeMs || (l.time ? l.time * 1000 : 0)) / 1000;
              var mm = Math.floor(t / 60);
              var ss = (t - mm * 60).toFixed(2).padStart(5, '0');
              return '[' + String(mm).padStart(2, '0') + ':' + ss + '] ' + (l.words || l.text || '');
            }).join('\n');
          }
          return JSON.stringify({ ok: !!(synced || plain), syncedLrc: String(synced), plainText: String(plain) });
        }
        return JSON.stringify({ ok: false, error: 'No lyrics found' });
      }

      if (action === 'handleUrl') {
        if (typeof ext.handleUrl !== 'function') return JSON.stringify({ ok: false });
        var hres = await ext.handleUrl.call(ext, args.url || '');
        if (!hres || typeof hres !== 'object') return JSON.stringify({ ok: false });
        return JSON.stringify({ ok: true, data: hres });
      }

      return JSON.stringify({ ok: false, error: 'Unknown action: ' + action });
    } catch (e) {
      return JSON.stringify({ ok: false, error: e && e.message ? e.message : String(e) });
    }
  };
})(globalThis);
)FMJS";

bool evalScriptWithPrelude(JSContext* ctx, const std::string& indexJs,
                           std::string& errorOut) {
    std::string prelude = std::string(kJsPreludePart1) + kJsPreludePart2;
    JSValue p = JS_Eval(ctx, prelude.data(), prelude.size(),
                        "<prelude>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(p)) {
        errorOut = jsExceptionToString(ctx);
        JS_FreeValue(ctx, p);
        return false;
    }
    JS_FreeValue(ctx, p);

    JSValue ev = JS_Eval(ctx, indexJs.data(), indexJs.size(),
                         "index.js", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(ev)) {
        errorOut = jsExceptionToString(ctx);
        JS_FreeValue(ctx, ev);
        return false;
    }
    JS_FreeValue(ctx, ev);
    return true;
}

bool drainPromise(JSRuntime* rt, JSContext* ctx, JSValue promise,
                  std::string& strOut, std::string& errorOut) {
    JSContext* ctx1 = nullptr;
    for (int iter = 0; iter < 10000; ++iter) {
        if (JS_IsPromise(promise) &&
            JS_PromiseState(ctx, promise) != JS_PROMISE_PENDING) {
            break;
        }
        int ret = JS_ExecutePendingJob(rt, &ctx1);
        if (ret < 0) {
            errorOut = jsExceptionToString(ctx1 ? ctx1 : ctx);
            return false;
        }
        if (ret == 0) break;
    }

    if (!JS_IsPromise(promise)) {
        strOut = jsValToStdString(ctx, promise);
        return true;
    }

    JSPromiseStateEnum st = JS_PromiseState(ctx, promise);
    JSValue res = JS_PromiseResult(ctx, promise);
    if (st == JS_PROMISE_FULFILLED) {
        strOut = jsValToStdString(ctx, res);
        JS_FreeValue(ctx, res);
        return true;
    }
    if (st == JS_PROMISE_REJECTED) {
        errorOut = jsValToStdString(ctx, res);
        if (errorOut.empty()) errorOut = "Promise rejected";
        JS_FreeValue(ctx, res);
        return false;
    }
    JS_FreeValue(ctx, res);
    errorOut = "Extension async call did not settle";
    return false;
}

// ─── GitHub URL / Registry Helpers ───────────────────────────────────────────

struct ParsedGitHubTarget {
    bool isGitHubRepo = false;
    bool isDirectFileUrl = false;
    std::string owner;
    std::string repo;
    std::string branch;
    std::string subPath;
    std::string rawUrl;
};

ParsedGitHubTarget parseGitHubInput(const std::string& inputRaw) {
    ParsedGitHubTarget t;
    std::string s = trimCopy(inputRaw);
    while (!s.empty() && s.back() == '/') s.pop_back();
    if (endsWithCI(s, ".git")) s.erase(s.size() - 4);
    if (s.empty()) return t;

    // Convert github.com/owner/repo/blob/branch/path -> raw.githubusercontent.com/owner/repo/branch/path
    {
        auto blobPos = s.find("github.com/");
        auto blobSeg = s.find("/blob/");
        if (blobPos != std::string::npos && blobSeg != std::string::npos) {
            std::string tail = s.substr(blobPos + 11);
            size_t segOffset = blobSeg - (blobPos + 11);
            tail.replace(segOffset, 6, "/");
            s = "https://raw.githubusercontent.com/" + tail;
        }
    }

    if (endsWithCI(s, ".spotiflac-ext") || endsWithCI(s, ".sflx") || endsWithCI(s, ".zip") || endsWithCI(s, "registry.json")) {
        t.isDirectFileUrl = true;
        t.rawUrl = s;
        return t;
    }

    // Extract owner/repo/(optional tree/branch/subpath)
    if (s.find("://") == std::string::npos) {
        auto slash = s.find('/');
        if (slash != std::string::npos) {
            t.isGitHubRepo = true;
            t.owner = s.substr(0, slash);
            std::string rest = s.substr(slash + 1);
            auto slash2 = rest.find('/');
            if (slash2 == std::string::npos) {
                t.repo = rest;
            } else {
                t.repo = rest.substr(0, slash2);
                t.subPath = rest.substr(slash2 + 1);
            }
            return t;
        }
    }

    auto ghPos = s.find("github.com/");
    if (ghPos != std::string::npos) {
        std::string tail = s.substr(ghPos + 11);
        std::vector<std::string> parts;
        std::stringstream ss(tail);
        std::string seg;
        while (std::getline(ss, seg, '/')) {
            if (!seg.empty()) parts.push_back(seg);
        }
        if (parts.size() >= 2) {
            t.isGitHubRepo = true;
            t.owner = parts[0];
            t.repo = parts[1];
            if (parts.size() >= 4 && (parts[2] == "tree" || parts[2] == "blob")) {
                t.branch = parts[3];
                for (size_t i = 4; i < parts.size(); ++i) {
                    if (!t.subPath.empty()) t.subPath += '/';
                    t.subPath += parts[i];
                }
            }
            return t;
        }
    }

    t.isDirectFileUrl = true;
    t.rawUrl = s;
    return t;
}

std::string resolveUrlAgainst(const std::string& baseRawUrl, const std::string& maybeRel) {
    std::string rel = trimCopy(maybeRel);
    if (startsWith(rel, "http://") || startsWith(rel, "https://")) return rel;
    while (startsWith(rel, "./")) rel.erase(0, 2);
    while (!rel.empty() && rel.front() == '/') rel.erase(0, 1);
    if (baseRawUrl.empty()) return rel;
    if (baseRawUrl.back() == '/') return baseRawUrl + rel;
    auto slash = baseRawUrl.rfind('/');
    if (slash == std::string::npos) return baseRawUrl + "/" + rel;
    return baseRawUrl.substr(0, slash + 1) + rel;
}

} // namespace

// ─── ExtensionHost Implementation ────────────────────────────────────────────

ExtensionHost::ExtensionHost(std::string storageRoot)
    : storageRoot_(normalizePath(std::move(storageRoot))) {
    if (!storageRoot_.empty()) ensureDirRecursive(storageRoot_);
}

static std::string trimCookieStr(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.pop_back();
    size_t p = 0;
    while (p < s.size() && (s[p] == ' ' || s[p] == '\t' || s[p] == '\r' || s[p] == '\n')) ++p;
    return s.substr(p);
}

void ExtensionHost::setStorageRoot(std::string storageRoot) {
    std::lock_guard<std::mutex> lock(mutex_);
    storageRoot_ = normalizePath(std::move(storageRoot));
    if (!storageRoot_.empty()) {
        ensureDirRecursive(storageRoot_);
        std::string saved = readFileString(joinPath(storageRoot_, "yt_cookie.txt"));
        if (!saved.empty()) ytCookie_ = trimCookieStr(saved);
    }
}

void ExtensionHost::setYouTubeCookie(std::string cookie) {
    std::lock_guard<std::mutex> lock(mutex_);
    ytCookie_ = trimCookieStr(std::move(cookie));
    if (!storageRoot_.empty()) {
        ensureDirRecursive(storageRoot_);
        writeFileString(joinPath(storageRoot_, "yt_cookie.txt"), ytCookie_);
    }
}

std::string ExtensionHost::youtubeCookie() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return ytCookie_;
}

void ExtensionHost::setHttpCallback(ExtHttpCallback cb) {
    std::lock_guard<std::mutex> lock(mutex_);
    httpCb_ = std::move(cb);
}

ExtHttpResponse ExtensionHost::performHttp(const ExtHttpRequest& req) const {
    ExtHttpCallback cbCopy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cbCopy = httpCb_;
    }
    if (!cbCopy) {
        ExtHttpResponse r;
        r.error = "No HTTP handler configured on this platform";
        return r;
    }
    return cbCopy(req);
}

bool ExtensionHost::loadExtensionInfo(const std::string& dirPath, ExtensionInfo& out) const {
    std::string manifestPath = joinPath(dirPath, "manifest.json");
    std::string indexPath = joinPath(dirPath, "index.js");
    if (!fileExists(manifestPath) || !fileExists(indexPath)) return false;

    std::string manifestRaw = readFileString(manifestPath);
    if (manifestRaw.empty()) return false;

    JsVm vm;
    if (!vm.valid()) return false;

    JSValue m = JS_ParseJSON(vm.ctx, manifestRaw.data(), manifestRaw.size(), "manifest.json");
    if (JS_IsException(m) || !JS_IsObject(m)) {
        if (JS_IsException(m)) JS_FreeValue(vm.ctx, JS_GetException(vm.ctx));
        JS_FreeValue(vm.ctx, m);
        return false;
    }

    auto slash = dirPath.find_last_of("/\\");
    std::string folderId = (slash == std::string::npos) ? dirPath : dirPath.substr(slash + 1);

    out = ExtensionInfo{};
    out.dirPath = dirPath;
    out.id = jsonGetStr(vm.ctx, m, "name");
    if (out.id.empty()) out.id = jsonGetStr(vm.ctx, m, "id");
    out.id = out.id.empty() ? folderId : sanitizeExtId(out.id);

    out.displayName = jsonGetStr(vm.ctx, m, "displayName");
    if (out.displayName.empty()) out.displayName = jsonGetStr(vm.ctx, m, "title");
    if (out.displayName.empty()) out.displayName = out.id;

    out.version = jsonGetStr(vm.ctx, m, "version", "1.0.0");
    out.description = jsonGetStr(vm.ctx, m, "description");
    out.author = jsonGetStr(vm.ctx, m, "author");
    out.type = jsonGetStr(vm.ctx, m, "type");

    std::string iconRel = jsonGetStr(vm.ctx, m, "icon");
    JS_FreeValue(vm.ctx, m);

    if (!iconRel.empty() && fileExists(joinPath(dirPath, iconRel))) {
        out.iconPath = joinPath(dirPath, iconRel);
    } else if (fileExists(joinPath(dirPath, "icon.png"))) {
        out.iconPath = joinPath(dirPath, "icon.png");
    } else if (fileExists(joinPath(dirPath, "icon.jpg"))) {
        out.iconPath = joinPath(dirPath, "icon.jpg");
    }

    // Read persisted state.json
    std::string stateRaw = readFileString(joinPath(dirPath, "state.json"));
    if (!stateRaw.empty()) {
        JSValue st = JS_ParseJSON(vm.ctx, stateRaw.data(), stateRaw.size(), "state.json");
        if (!JS_IsException(st) && JS_IsObject(st)) {
            out.enabled = jsonGetBool(vm.ctx, st, "enabled", true);
            out.sourceUrl = jsonGetStr(vm.ctx, st, "sourceUrl");
            out.hasSearch = jsonGetBool(vm.ctx, st, "hasSearch", false);
            out.hasDownload = jsonGetBool(vm.ctx, st, "hasDownload", false);
            out.hasLyrics = jsonGetBool(vm.ctx, st, "hasLyrics", false);
        } else if (JS_IsException(st)) {
            JS_FreeValue(vm.ctx, JS_GetException(vm.ctx));
        }
        JS_FreeValue(vm.ctx, st);
    }

    if (!out.hasSearch && !out.hasDownload && !out.hasLyrics) {
        std::string js = readFileString(indexPath);
        out.hasSearch = (js.find("customSearch") != std::string::npos ||
                         js.find("searchTracks") != std::string::npos ||
                         js.find("search(") != std::string::npos);
        out.hasDownload = (js.find("getDownloadUrl") != std::string::npos ||
                           js.find("resolveDownload") != std::string::npos ||
                           js.find("getStreamUrl") != std::string::npos ||
                           js.find("downloadTrack") != std::string::npos ||
                           js.find("handleUrl") != std::string::npos);
        out.hasLyrics = (js.find("getLyrics") != std::string::npos ||
                         js.find("fetchLyrics") != std::string::npos);
    }

    return true;
}

std::vector<ExtensionInfo> ExtensionHost::listExtensions() const {
    std::string rootCopy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        rootCopy = storageRoot_;
    }
    std::vector<ExtensionInfo> list;
    for (const auto& sub : listSubdirectories(rootCopy)) {
        ExtensionInfo info;
        if (loadExtensionInfo(sub, info)) {
            list.push_back(std::move(info));
        }
    }
    std::sort(list.begin(), list.end(), [](const ExtensionInfo& a, const ExtensionInfo& b) {
        return toLowerAscii(a.displayName) < toLowerAscii(b.displayName);
    });
    return list;
}

bool ExtensionHost::setEnabled(const std::string& extId, bool enabled) {
    std::string dir;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        dir = joinPath(storageRoot_, sanitizeExtId(extId));
    }
    ExtensionInfo info;
    if (!loadExtensionInfo(dir, info)) return false;

    JsVm vm;
    if (!vm.valid()) return false;
    JSValue st = JS_NewObject(vm.ctx);
    JS_SetPropertyStr(vm.ctx, st, "enabled", JS_NewBool(vm.ctx, enabled));
    JS_SetPropertyStr(vm.ctx, st, "sourceUrl", JS_NewStringLen(vm.ctx, info.sourceUrl.data(), info.sourceUrl.size()));
    JS_SetPropertyStr(vm.ctx, st, "hasSearch", JS_NewBool(vm.ctx, info.hasSearch));
    JS_SetPropertyStr(vm.ctx, st, "hasDownload", JS_NewBool(vm.ctx, info.hasDownload));
    JS_SetPropertyStr(vm.ctx, st, "hasLyrics", JS_NewBool(vm.ctx, info.hasLyrics));
    std::string json = serializeKvJson(vm.ctx, st);
    JS_FreeValue(vm.ctx, st);
    return !json.empty() && writeFileString(joinPath(dir, "state.json"), json);
}

bool ExtensionHost::removeExtension(const std::string& extId) {
    std::string dir;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        dir = joinPath(storageRoot_, sanitizeExtId(extId));
    }
    return removeDirRecursive(dir);
}

ExtImportResult ExtensionHost::installUnpacked(const std::string& manifestJson,
                                               const std::string& indexJs,
                                               const std::vector<uint8_t>& iconBytes,
                                               const std::string& iconExt,
                                               const std::string& fallbackName,
                                               const std::string& sourceUrl) {
    ExtImportResult res;
    if (manifestJson.empty()) {
        res.error = "Missing manifest.json";
        return res;
    }
    if (indexJs.empty()) {
        res.error = "Missing index.js";
        return res;
    }

    std::string id;
    {
        JsVm vm;
        if (!vm.valid()) {
            res.error = "Failed to initialize JS runtime";
            return res;
        }
        JSValue m = JS_ParseJSON(vm.ctx, manifestJson.data(), manifestJson.size(), "manifest.json");
        if (JS_IsException(m) || !JS_IsObject(m)) {
            res.error = "Invalid manifest.json format";
            if (JS_IsException(m)) JS_FreeValue(vm.ctx, JS_GetException(vm.ctx));
            JS_FreeValue(vm.ctx, m);
            return res;
        }
        id = jsonGetStr(vm.ctx, m, "name");
        if (id.empty()) id = jsonGetStr(vm.ctx, m, "id");
        if (id.empty()) id = jsonGetStr(vm.ctx, m, "displayName");
        JS_FreeValue(vm.ctx, m);
    }
    if (id.empty()) id = fallbackName;
    id = sanitizeExtId(id);

    std::string dir;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (storageRoot_.empty()) {
            res.error = "Extension storage directory not configured";
            return res;
        }
        ensureDirRecursive(storageRoot_);
        dir = joinPath(storageRoot_, id);
        ensureDirRecursive(dir);
    }

    if (!writeFileString(joinPath(dir, "manifest.json"), manifestJson) ||
        !writeFileString(joinPath(dir, "index.js"), indexJs)) {
        res.error = "Failed to write extension files";
        return res;
    }

    if (!iconBytes.empty()) {
        std::string iconFile = iconExt.empty() ? "icon.png" : ("icon" + iconExt);
        writeFileBytes(joinPath(dir, iconFile), iconBytes.data(), iconBytes.size());
    }

    // Inspect capabilities statically/cleanly using QuickJS without hitting network
    bool hasSearch = false, hasDownload = false, hasLyrics = false;
    {
        JsVm vm;
        if (vm.valid()) {
            JsRunContext rc;
            rc.storagePath = joinPath(dir, "storage.json");
            JS_SetContextOpaque(vm.ctx, &rc);
            JSValue g = JS_GetGlobalObject(vm.ctx);
            JS_SetPropertyStr(vm.ctx, g, "__nativeHttp", JS_NewCFunction(vm.ctx, jsNativeHttp, "__nativeHttp", 5));
            JS_SetPropertyStr(vm.ctx, g, "__nativeStorageGet", JS_NewCFunction(vm.ctx, jsNativeStorageGet, "__nativeStorageGet", 1));
            JS_SetPropertyStr(vm.ctx, g, "__nativeStorageSet", JS_NewCFunction(vm.ctx, jsNativeStorageSet, "__nativeStorageSet", 2));
            JS_SetPropertyStr(vm.ctx, g, "__nativeLog", JS_NewCFunction(vm.ctx, jsNativeLog, "__nativeLog", 1));
            JS_SetPropertyStr(vm.ctx, g, "__nativeSleep", JS_NewCFunction(vm.ctx, jsNativeSleep, "__nativeSleep", 1));
            JS_FreeValue(vm.ctx, g);

            std::string evalErr;
            if (evalScriptWithPrelude(vm.ctx, indexJs, evalErr)) {
                JSValue capEval = JS_Eval(vm.ctx, "globalThis.__fmusicCapabilities()", 32, "<caps>", JS_EVAL_TYPE_GLOBAL);
                if (!JS_IsException(capEval)) {
                    std::string capJson = jsValToStdString(vm.ctx, capEval);
                    JSValue cObj = JS_ParseJSON(vm.ctx, capJson.data(), capJson.size(), "<caps>");
                    if (!JS_IsException(cObj)) {
                        hasSearch = jsonGetBool(vm.ctx, cObj, "hasSearch", false);
                        hasDownload = jsonGetBool(vm.ctx, cObj, "hasDownload", false);
                        hasLyrics = jsonGetBool(vm.ctx, cObj, "hasLyrics", false);
                    } else {
                        JS_FreeValue(vm.ctx, JS_GetException(vm.ctx));
                    }
                    JS_FreeValue(vm.ctx, cObj);
                } else {
                    JS_FreeValue(vm.ctx, JS_GetException(vm.ctx));
                }
                JS_FreeValue(vm.ctx, capEval);
            }
        }
    }

    {
        JsVm vm;
        if (vm.valid()) {
            JSValue st = JS_NewObject(vm.ctx);
            JS_SetPropertyStr(vm.ctx, st, "enabled", JS_NewBool(vm.ctx, true));
            JS_SetPropertyStr(vm.ctx, st, "sourceUrl", JS_NewStringLen(vm.ctx, sourceUrl.data(), sourceUrl.size()));
            JS_SetPropertyStr(vm.ctx, st, "hasSearch", JS_NewBool(vm.ctx, hasSearch));
            JS_SetPropertyStr(vm.ctx, st, "hasDownload", JS_NewBool(vm.ctx, hasDownload));
            JS_SetPropertyStr(vm.ctx, st, "hasLyrics", JS_NewBool(vm.ctx, hasLyrics));
            std::string json = serializeKvJson(vm.ctx, st);
            JS_FreeValue(vm.ctx, st);
            if (!json.empty()) writeFileString(joinPath(dir, "state.json"), json);
        }
    }

    ExtensionInfo info;
    if (!loadExtensionInfo(dir, info)) {
        res.error = "Installed files failed validation";
        return res;
    }
    res.ok = true;
    res.imported.push_back(std::move(info));
    return res;
}

ExtImportResult ExtensionHost::importArchiveFile(const std::string& filePath,
                                                 const std::string& sourceUrl) {
    ExtImportResult res;
    std::vector<uint8_t> bytes;
    if (!readFileBytes(filePath, bytes) || bytes.empty()) {
        res.error = "Cannot read extension file: " + filePath;
        return res;
    }
    auto slash = filePath.find_last_of("/\\");
    std::string base = (slash == std::string::npos) ? filePath : filePath.substr(slash + 1);
    auto dot = base.find_last_of('.');
    if (dot != std::string::npos) base.erase(dot);
    return importArchiveBytes(bytes, base, sourceUrl);
}

ExtImportResult ExtensionHost::importArchiveBytes(const std::vector<uint8_t>& zipBytes,
                                                  const std::string& fallbackName,
                                                  const std::string& sourceUrl) {
    ExtImportResult res;
    if (zipBytes.empty()) {
        res.error = "Empty extension archive";
        return res;
    }

    mz_zip_archive zip;
    std::memset(&zip, 0, sizeof(zip));
    if (!mz_zip_reader_init_mem(&zip, zipBytes.data(), zipBytes.size(), 0)) {
        res.error = "Invalid .spotiflac-ext / ZIP archive";
        return res;
    }

    struct ZipEntry {
        mz_uint index;
        std::string path;
    };
    std::vector<ZipEntry> entries;
    mz_uint numFiles = mz_zip_reader_get_num_files(&zip);
    for (mz_uint i = 0; i < numFiles; ++i) {
        if (mz_zip_reader_is_file_a_directory(&zip, i)) continue;
        mz_uint needed = mz_zip_reader_get_filename(&zip, i, nullptr, 0);
        if (needed == 0) continue;
        std::string name(needed, '\0');
        mz_zip_reader_get_filename(&zip, i, &name[0], needed);
        while (!name.empty() && name.back() == '\0') name.pop_back();
        name = stripZipDots(name);
        if (!isSafeRelPath(name)) continue;
        entries.push_back({i, name});
    }

    // Find shallowest manifest.json
    std::string prefix;
    int bestIndex = -1;
    int bestDepth = 999;
    for (size_t k = 0; k < entries.size(); ++k) {
        const std::string& p = entries[k].path;
        std::string lower = toLowerAscii(p);
        if (lower == "manifest.json" || endsWithCI(lower, "/manifest.json")) {
            int depth = static_cast<int>(std::count(p.begin(), p.end(), '/'));
            if (depth < bestDepth) {
                bestDepth = depth;
                bestIndex = static_cast<int>(k);
                auto slash = p.rfind('/');
                prefix = (slash == std::string::npos) ? "" : p.substr(0, slash + 1);
            }
        }
    }

    if (bestIndex < 0) {
        mz_zip_reader_end(&zip);
        res.error = "Archive does not contain manifest.json";
        return res;
    }

    auto extractIndex = [&](mz_uint idx) -> std::vector<uint8_t> {
        size_t sz = 0;
        void* ptr = mz_zip_reader_extract_to_heap(&zip, idx, &sz, 0);
        if (!ptr) return {};
        std::vector<uint8_t> out(static_cast<const uint8_t*>(ptr),
                                 static_cast<const uint8_t*>(ptr) + sz);
        mz_free(ptr);
        return out;
    };

    auto findRel = [&](const std::string& targetRel) -> int {
        std::string wanted = toLowerAscii(prefix + targetRel);
        for (size_t k = 0; k < entries.size(); ++k) {
            if (toLowerAscii(entries[k].path) == wanted) return static_cast<int>(entries[k].index);
        }
        return -1;
    };

    std::vector<uint8_t> manBytes = extractIndex(entries[static_cast<size_t>(bestIndex)].index);
    std::string manifestJson(reinterpret_cast<const char*>(manBytes.data()), manBytes.size());

    int idxJsEntry = findRel("index.js");
    if (idxJsEntry < 0) {
        mz_zip_reader_end(&zip);
        res.error = "Archive does not contain index.js";
        return res;
    }
    std::vector<uint8_t> jsBytes = extractIndex(static_cast<mz_uint>(idxJsEntry));
    std::string indexJs(reinterpret_cast<const char*>(jsBytes.data()), jsBytes.size());

    // Optional icon (from manifest.icon or icon.png / icon.jpg)
    std::string iconName = "icon.png";
    {
        JsVm vm;
        if (vm.valid()) {
            JSValue m = JS_ParseJSON(vm.ctx, manifestJson.data(), manifestJson.size(), "manifest.json");
            if (!JS_IsException(m) && JS_IsObject(m)) {
                std::string mi = jsonGetStr(vm.ctx, m, "icon");
                if (!mi.empty()) iconName = mi;
            } else if (JS_IsException(m)) {
                JS_FreeValue(vm.ctx, JS_GetException(vm.ctx));
            }
            JS_FreeValue(vm.ctx, m);
        }
    }

    std::vector<uint8_t> iconBytes;
    std::string iconExt = ".png";
    int iconEntry = findRel(iconName);
    if (iconEntry < 0 && iconName != "icon.png") iconEntry = findRel("icon.png");
    if (iconEntry < 0) {
        iconEntry = findRel("icon.jpg");
        if (iconEntry >= 0) iconExt = ".jpg";
    } else if (endsWithCI(iconName, ".jpg") || endsWithCI(iconName, ".jpeg")) {
        iconExt = ".jpg";
    }
    if (iconEntry >= 0) {
        iconBytes = extractIndex(static_cast<mz_uint>(iconEntry));
    }

    mz_zip_reader_end(&zip);
    return installUnpacked(manifestJson, indexJs, iconBytes, iconExt, fallbackName, sourceUrl);
}

ExtImportResult ExtensionHost::importFromGitHub(const std::string& repoOrUrl) {
    ExtImportResult res;
    ParsedGitHubTarget t = parseGitHubInput(repoOrUrl);

    auto downloadBytes = [&](const std::string& url, std::vector<uint8_t>& bytesOut,
                             std::string& textOut, std::string& errOut) -> bool {
        ExtHttpRequest req;
        req.method = "GET";
        req.url = url;
        req.timeoutMs = 25000;
        req.headers = {
            {"User-Agent", "FMusic/1.3"},
            {"Accept", "*/*"}
        };
        ExtHttpResponse resp = performHttp(req);
        if (!resp.ok()) {
            errOut = resp.error.empty() ? ("HTTP " + std::to_string(resp.status)) : resp.error;
            return false;
        }
        bytesOut = std::move(resp.rawBytes);
        if (bytesOut.empty() && !resp.body.empty()) {
            bytesOut.assign(resp.body.begin(), resp.body.end());
        }
        textOut = !resp.body.empty()
            ? std::move(resp.body)
            : std::string(reinterpret_cast<const char*>(bytesOut.data()), bytesOut.size());
        return true;
    };

    auto installFromRegistryJson = [&](const std::string& jsonStr,
                                       const std::string& baseUrl) -> ExtImportResult {
        ExtImportResult r;
        JsVm vm;
        if (!vm.valid()) {
            r.error = "JS runtime init failed";
            return r;
        }
        JSValue root = JS_ParseJSON(vm.ctx, jsonStr.data(), jsonStr.size(), "registry.json");
        if (JS_IsException(root) || !JS_IsObject(root)) {
            r.error = "Invalid registry.json";
            if (JS_IsException(root)) JS_FreeValue(vm.ctx, JS_GetException(vm.ctx));
            JS_FreeValue(vm.ctx, root);
            return r;
        }

        JSValue arr = JS_GetPropertyStr(vm.ctx, root, "extensions");
        if (!JS_IsArray(arr)) {
            JS_FreeValue(vm.ctx, arr);
            arr = JS_DupValue(vm.ctx, root);
        }
        if (!JS_IsArray(arr)) {
            JS_FreeValue(vm.ctx, arr);
            JS_FreeValue(vm.ctx, root);
            r.error = "registry.json has no extensions list";
            return r;
        }

        JSValue lenVal = JS_GetPropertyStr(vm.ctx, arr, "length");
        int32_t len = 0;
        JS_ToInt32(vm.ctx, &len, lenVal);
        JS_FreeValue(vm.ctx, lenVal);

        std::string lastErr;
        for (int32_t i = 0; i < len; ++i) {
            JSValue item = JS_GetPropertyUint32(vm.ctx, arr, static_cast<uint32_t>(i));
            if (JS_IsObject(item)) {
                std::string name = jsonGetStr(vm.ctx, item, "name");
                if (name.empty()) name = jsonGetStr(vm.ctx, item, "id");
                std::string dl = jsonGetStr(vm.ctx, item, "downloadUrl");
                if (dl.empty()) dl = jsonGetStr(vm.ctx, item, "download_url");
                if (dl.empty()) dl = jsonGetStr(vm.ctx, item, "url");
                if (dl.empty()) dl = jsonGetStr(vm.ctx, item, "archive");
                std::string path = jsonGetStr(vm.ctx, item, "path");

                if (!dl.empty()) {
                    std::string resolved = resolveUrlAgainst(baseUrl, dl);
                    std::vector<uint8_t> b;
                    std::string txt, err;
                    if (downloadBytes(resolved, b, txt, err)) {
                        auto sub = importArchiveBytes(b, name.empty() ? "extension" : name, resolved);
                        if (sub.ok) {
                            for (auto& imp : sub.imported) r.imported.push_back(std::move(imp));
                        } else {
                            lastErr = sub.error;
                        }
                    } else {
                        lastErr = err;
                    }
                } else if (!path.empty()) {
                    std::string folderBase = resolveUrlAgainst(baseUrl, path);
                    if (endsWithCI(folderBase, ".spotiflac-ext") || endsWithCI(folderBase, ".zip")) {
                        std::vector<uint8_t> b;
                        std::string txt, err;
                        if (downloadBytes(folderBase, b, txt, err)) {
                            auto sub = importArchiveBytes(b, name.empty() ? "extension" : name, folderBase);
                            if (sub.ok) r.imported.insert(r.imported.end(), sub.imported.begin(), sub.imported.end());
                            else lastErr = sub.error;
                        }
                    } else {
                        if (folderBase.back() != '/') folderBase.push_back('/');
                        std::vector<uint8_t> mb, jb, ib;
                        std::string manTxt, jsTxt, iTxt, err;
                        if (downloadBytes(folderBase + "manifest.json", mb, manTxt, err) &&
                            downloadBytes(folderBase + "index.js", jb, jsTxt, err)) {
                            std::string dummy;
                            downloadBytes(folderBase + "icon.png", ib, dummy, dummy);
                            auto sub = installUnpacked(manTxt, jsTxt, ib, ".png",
                                                       name.empty() ? "extension" : name, folderBase);
                            if (sub.ok) r.imported.insert(r.imported.end(), sub.imported.begin(), sub.imported.end());
                            else lastErr = sub.error;
                        } else {
                            lastErr = err;
                        }
                    }
                }
            }
            JS_FreeValue(vm.ctx, item);
        }

        JS_FreeValue(vm.ctx, arr);
        JS_FreeValue(vm.ctx, root);
        r.ok = !r.imported.empty();
        if (!r.ok) r.error = lastErr.empty() ? "No extensions imported from registry" : lastErr;
        return r;
    };

    if (t.isDirectFileUrl) {
        std::vector<uint8_t> b;
        std::string txt, err;
        if (!downloadBytes(t.rawUrl, b, txt, err)) {
            res.error = "Download failed: " + err;
            return res;
        }
        if (endsWithCI(t.rawUrl, "registry.json") || (!txt.empty() && txt.front() == '{')) {
            return installFromRegistryJson(txt, t.rawUrl);
        }
        auto slash = t.rawUrl.rfind('/');
        std::string base = (slash == std::string::npos) ? "extension" : t.rawUrl.substr(slash + 1);
        auto dot = base.find_last_of('.');
        if (dot != std::string::npos) base.erase(dot);
        return importArchiveBytes(b, base, t.rawUrl);
    }

    if (!t.isGitHubRepo || t.owner.empty() || t.repo.empty()) {
        res.error = "Invalid GitHub URL or owner/repo";
        return res;
    }

    std::vector<std::string> branches;
    if (!t.branch.empty()) branches.push_back(t.branch);
    else branches = {"main", "master"};

    std::string subPrefix = t.subPath.empty() ? "" : (t.subPath + "/");

    // 1. Check registry.json at repo/subPath root
    for (const auto& br : branches) {
        std::string baseRaw = "https://raw.githubusercontent.com/" + t.owner + "/" + t.repo + "/" + br + "/" + subPrefix;
        std::vector<uint8_t> rb;
        std::string regTxt, err;
        if (downloadBytes(baseRaw + "registry.json", rb, regTxt, err)) {
            auto r = installFromRegistryJson(regTxt, baseRaw);
            if (r.ok) return r;
        }
    }

    // 2. Check unpacked manifest.json + index.js directly at repo/subPath root
    for (const auto& br : branches) {
        std::string baseRaw = "https://raw.githubusercontent.com/" + t.owner + "/" + t.repo + "/" + br + "/" + subPrefix;
        std::vector<uint8_t> mb, jb, ib;
        std::string manTxt, jsTxt, iTxt, err;
        if (downloadBytes(baseRaw + "manifest.json", mb, manTxt, err) &&
            downloadBytes(baseRaw + "index.js", jb, jsTxt, err)) {
            std::string dummy;
            downloadBytes(baseRaw + "icon.png", ib, dummy, dummy);
            return installUnpacked(manTxt, jsTxt, ib, ".png", t.repo,
                                   "https://github.com/" + t.owner + "/" + t.repo);
        }
    }

    // 3. Inspect GitHub Contents API for *.spotiflac-ext archives in root or subPath
    {
        std::string apiUrl = "https://api.github.com/repos/" + t.owner + "/" + t.repo + "/contents/" + t.subPath;
        if (!t.branch.empty()) apiUrl += "?ref=" + t.branch;
        std::vector<uint8_t> ab;
        std::string apiTxt, err;
        if (downloadBytes(apiUrl, ab, apiTxt, err)) {
            JsVm vm;
            if (vm.valid()) {
                JSValue arr = JS_ParseJSON(vm.ctx, apiTxt.data(), apiTxt.size(), "<gh-contents>");
                if (!JS_IsException(arr) && JS_IsArray(arr)) {
                    JSValue lenV = JS_GetPropertyStr(vm.ctx, arr, "length");
                    int32_t len = 0;
                    JS_ToInt32(vm.ctx, &len, lenV);
                    JS_FreeValue(vm.ctx, lenV);
                    for (int32_t i = 0; i < len; ++i) {
                        JSValue item = JS_GetPropertyUint32(vm.ctx, arr, static_cast<uint32_t>(i));
                        std::string name = jsonGetStr(vm.ctx, item, "name");
                        std::string dl = jsonGetStr(vm.ctx, item, "download_url");
                        if (endsWithCI(name, ".spotiflac-ext") && !dl.empty()) {
                            std::vector<uint8_t> b;
                            std::string txt, dErr;
                            if (downloadBytes(dl, b, txt, dErr)) {
                                auto sub = importArchiveBytes(b, name, dl);
                                if (sub.ok) {
                                    res.imported.insert(res.imported.end(), sub.imported.begin(), sub.imported.end());
                                }
                            }
                        }
                        JS_FreeValue(vm.ctx, item);
                    }
                } else if (JS_IsException(arr)) {
                    JS_FreeValue(vm.ctx, JS_GetException(vm.ctx));
                }
                JS_FreeValue(vm.ctx, arr);
            }
            if (!res.imported.empty()) {
                res.ok = true;
                return res;
            }
        }
    }

    // 4. Inspect GitHub Latest Release assets for *.spotiflac-ext
    {
        std::string relApi = "https://api.github.com/repos/" + t.owner + "/" + t.repo + "/releases/latest";
        std::vector<uint8_t> rb;
        std::string relTxt, err;
        if (downloadBytes(relApi, rb, relTxt, err)) {
            JsVm vm;
            if (vm.valid()) {
                JSValue relObj = JS_ParseJSON(vm.ctx, relTxt.data(), relTxt.size(), "<gh-release>");
                if (!JS_IsException(relObj) && JS_IsObject(relObj)) {
                    JSValue assets = JS_GetPropertyStr(vm.ctx, relObj, "assets");
                    if (JS_IsArray(assets)) {
                        JSValue lenV = JS_GetPropertyStr(vm.ctx, assets, "length");
                        int32_t len = 0;
                        JS_ToInt32(vm.ctx, &len, lenV);
                        JS_FreeValue(vm.ctx, lenV);
                        for (int32_t i = 0; i < len; ++i) {
                            JSValue item = JS_GetPropertyUint32(vm.ctx, assets, static_cast<uint32_t>(i));
                            std::string name = jsonGetStr(vm.ctx, item, "name");
                            std::string dl = jsonGetStr(vm.ctx, item, "browser_download_url");
                            if (endsWithCI(name, ".spotiflac-ext") && !dl.empty()) {
                                std::vector<uint8_t> b;
                                std::string txt, dErr;
                                if (downloadBytes(dl, b, txt, dErr)) {
                                    auto sub = importArchiveBytes(b, name, dl);
                                    if (sub.ok) {
                                        res.imported.insert(res.imported.end(), sub.imported.begin(), sub.imported.end());
                                    }
                                }
                            }
                            JS_FreeValue(vm.ctx, item);
                        }
                    }
                    JS_FreeValue(vm.ctx, assets);
                } else if (JS_IsException(relObj)) {
                    JS_FreeValue(vm.ctx, JS_GetException(vm.ctx));
                }
                JS_FreeValue(vm.ctx, relObj);
            }
            if (!res.imported.empty()) {
                res.ok = true;
                return res;
            }
        }
    }

    res.error = "Could not find registry.json, manifest.json + index.js, or .spotiflac-ext in repo";
    return res;
}

bool ExtensionHost::runExtensionMethod(const ExtensionInfo& ext,
                                       const std::string& action,
                                       const std::string& argsJson,
                                       std::string& resultJsonOut,
                                       std::string& errorOut) const {
    std::string indexJs = readFileString(joinPath(ext.dirPath, "index.js"));
    if (indexJs.empty()) {
        errorOut = "Missing index.js";
        return false;
    }

    JsVm vm;
    if (!vm.valid()) {
        errorOut = "Failed to initialize JS runtime";
        return false;
    }

    JsRunContext rc;
    rc.storagePath = joinPath(ext.dirPath, "storage.json");
    {
        std::lock_guard<std::mutex> lock(mutex_);
        rc.httpCb = httpCb_;
    }
    JS_SetContextOpaque(vm.ctx, &rc);

    JSValue g = JS_GetGlobalObject(vm.ctx);
    JS_SetPropertyStr(vm.ctx, g, "__nativeHttp", JS_NewCFunction(vm.ctx, jsNativeHttp, "__nativeHttp", 5));
    JS_SetPropertyStr(vm.ctx, g, "__nativeStorageGet", JS_NewCFunction(vm.ctx, jsNativeStorageGet, "__nativeStorageGet", 1));
    JS_SetPropertyStr(vm.ctx, g, "__nativeStorageSet", JS_NewCFunction(vm.ctx, jsNativeStorageSet, "__nativeStorageSet", 2));
    JS_SetPropertyStr(vm.ctx, g, "__nativeLog", JS_NewCFunction(vm.ctx, jsNativeLog, "__nativeLog", 1));
    JS_SetPropertyStr(vm.ctx, g, "__nativeSleep", JS_NewCFunction(vm.ctx, jsNativeSleep, "__nativeSleep", 1));

    if (!evalScriptWithPrelude(vm.ctx, indexJs, errorOut)) {
        JS_FreeValue(vm.ctx, g);
        return false;
    }

    JSValue callFn = JS_GetPropertyStr(vm.ctx, g, "__fmusicCall");
    JS_FreeValue(vm.ctx, g);
    if (!JS_IsFunction(vm.ctx, callFn)) {
        JS_FreeValue(vm.ctx, callFn);
        errorOut = "Internal bridge missing";
        return false;
    }

    JSValue argv[2] = {
        JS_NewStringLen(vm.ctx, action.data(), action.size()),
        JS_NewStringLen(vm.ctx, argsJson.data(), argsJson.size())
    };
    JSValue promise = JS_Call(vm.ctx, callFn, JS_UNDEFINED, 2, argv);
    JS_FreeValue(vm.ctx, argv[0]);
    JS_FreeValue(vm.ctx, argv[1]);
    JS_FreeValue(vm.ctx, callFn);

    if (JS_IsException(promise)) {
        errorOut = jsExceptionToString(vm.ctx);
        JS_FreeValue(vm.ctx, promise);
        flushStorageIfDirty(rc);
        return false;
    }

    bool settled = drainPromise(vm.rt, vm.ctx, promise, resultJsonOut, errorOut);
    JS_FreeValue(vm.ctx, promise);
    flushStorageIfDirty(rc);
    return settled;
}

std::vector<ExtTrack> ExtensionHost::search(const std::string& extId,
                                            const std::string& query,
                                            std::string* errorOut) const {
    std::vector<ExtTrack> tracks;
    auto all = listExtensions();
    const ExtensionInfo* target = nullptr;
    std::string san = sanitizeExtId(extId);
    for (const auto& e : all) {
        if (e.id == extId || e.id == san) { target = &e; break; }
    }
    if (!target) {
        if (errorOut) *errorOut = "Extension not found: " + extId;
        return tracks;
    }

    std::string argsJson;
    {
        JsVm vm;
        if (!vm.valid()) return tracks;
        JSValue obj = JS_NewObject(vm.ctx);
        JS_SetPropertyStr(vm.ctx, obj, "query", JS_NewStringLen(vm.ctx, query.data(), query.size()));
        argsJson = serializeKvJson(vm.ctx, obj);
        JS_FreeValue(vm.ctx, obj);
    }

    std::string resJson, err;
    if (!runExtensionMethod(*target, "search", argsJson, resJson, err)) {
        if (errorOut) *errorOut = err;
        return tracks;
    }

    JsVm vm;
    if (!vm.valid()) return tracks;
    JSValue root = JS_ParseJSON(vm.ctx, resJson.data(), resJson.size(), "<search-res>");
    if (JS_IsException(root) || !JS_IsObject(root)) {
        if (errorOut) *errorOut = "Invalid search result JSON";
        if (JS_IsException(root)) JS_FreeValue(vm.ctx, JS_GetException(vm.ctx));
        JS_FreeValue(vm.ctx, root);
        return tracks;
    }

    if (!jsonGetBool(vm.ctx, root, "ok", false)) {
        if (errorOut) *errorOut = jsonGetStr(vm.ctx, root, "error", "Search failed");
        JS_FreeValue(vm.ctx, root);
        return tracks;
    }

    JSValue arr = JS_GetPropertyStr(vm.ctx, root, "tracks");
    if (JS_IsArray(arr)) {
        JSValue lenV = JS_GetPropertyStr(vm.ctx, arr, "length");
        int32_t len = 0;
        JS_ToInt32(vm.ctx, &len, lenV);
        JS_FreeValue(vm.ctx, lenV);
        for (int32_t i = 0; i < len; ++i) {
            JSValue item = JS_GetPropertyUint32(vm.ctx, arr, static_cast<uint32_t>(i));
            if (JS_IsObject(item)) {
                ExtTrack tr;
                tr.id = jsonGetStr(vm.ctx, item, "id");
                tr.title = jsonGetStr(vm.ctx, item, "title");
                tr.artist = jsonGetStr(vm.ctx, item, "artist");
                tr.album = jsonGetStr(vm.ctx, item, "album");
                tr.durationSec = jsonGetInt(vm.ctx, item, "durationSec", 0);
                tr.durationText = jsonGetStr(vm.ctx, item, "durationText");
                tr.coverUrl = jsonGetStr(vm.ctx, item, "coverUrl");
                tr.externalUrl = jsonGetStr(vm.ctx, item, "externalUrl");
                tr.sourceExtId = target->id;
                if (!tr.title.empty() || !tr.id.empty()) {
                    tracks.push_back(std::move(tr));
                }
            }
            JS_FreeValue(vm.ctx, item);
        }
    }
    JS_FreeValue(vm.ctx, arr);
    JS_FreeValue(vm.ctx, root);
    return tracks;
}

std::vector<ExtTrack> ExtensionHost::searchAll(const std::string& query,
                                               std::string* errorOut) const {
    std::vector<ExtTrack> combined;
    std::string lastErr;
    bool anySearchable = false;
    for (const auto& ext : listExtensions()) {
        if (!ext.enabled || !ext.hasSearch) continue;
        anySearchable = true;
        std::string err;
        auto sub = search(ext.id, query, &err);
        if (!err.empty()) lastErr = ext.displayName + ": " + err;
        combined.insert(combined.end(), sub.begin(), sub.end());
    }
    if (combined.empty() && errorOut) {
        *errorOut = anySearchable ? lastErr : "No active search extension installed";
    }
    return combined;
}

std::vector<ExtTrack> ExtensionHost::searchYouTubeMusicDirect(const std::string& query,
                                                              std::string* errorOut) const {
    std::vector<ExtTrack> tracks;
    if (query.empty()) return tracks;

    std::string reqBody;
    {
        JsVm vm;
        if (!vm.valid()) return tracks;
        JSValue qVal = JS_NewStringLen(vm.ctx, query.data(), query.size());
        JSValue jv = JS_JSONStringify(vm.ctx, qVal, JS_UNDEFINED, JS_UNDEFINED);
        std::string qJson = jsValToStdString(vm.ctx, jv);
        JS_FreeValue(vm.ctx, jv);
        JS_FreeValue(vm.ctx, qVal);
        reqBody = std::string("{\"context\":{\"client\":{\"clientName\":\"WEB_REMIX\",\"clientVersion\":\"1.20241120.01.00\",\"hl\":\"en\",\"gl\":\"US\"}},\"query\":")
                + qJson + ",\"params\":\"EgWKAQIIAWoMEAMQBBAJEAoQBRAV\"}";
    }

    ExtHttpRequest req;
    req.method = "POST";
    req.url = "https://music.youtube.com/youtubei/v1/search?prettyPrint=false";
    req.timeoutMs = 20000;
    req.headers = {
        {"Content-Type", "application/json"},
        {"User-Agent", "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/125.0.0.0 Safari/537.36"},
        {"Origin", "https://music.youtube.com"},
        {"Referer", "https://music.youtube.com/"}
    };
    req.body = reqBody;
    ExtHttpResponse resp = performHttp(req);
    if (!resp.ok() || resp.body.empty()) {
        if (errorOut) {
            *errorOut = resp.error.empty()
                ? ("YouTube Music HTTP " + std::to_string(resp.status))
                : resp.error;
        }
        return tracks;
    }

    JsVm vm;
    if (!vm.valid()) return tracks;
    static const char* kYtSearchParser = R"JS(
(function(raw) {
  try {
    var root = JSON.parse(raw);
    var out = [];
    var seen = {};
    function runsText(obj) {
      if (!obj) return '';
      if (typeof obj.simpleText === 'string') return obj.simpleText;
      if (Array.isArray(obj.runs)) return obj.runs.map(function(r){ return r.text || ''; }).join('');
      return '';
    }
    function parseDur(s) {
      if (!s) return 0;
      var p = s.trim().split(':').map(Number);
      if (p.some(isNaN)) return 0;
      if (p.length === 2) return p[0] * 60 + p[1];
      if (p.length === 3) return p[0] * 3600 + p[1] * 60 + p[2];
      return 0;
    }
    function walk(node) {
      if (!node || typeof node !== 'object') return;
      if (Array.isArray(node)) { for (var i = 0; i < node.length; i++) walk(node[i]); return; }
      var r = node.musicResponsiveListItemRenderer;
      if (r && r.flexColumns && r.flexColumns.length > 0) {
        var vid = (r.playlistItemData && r.playlistItemData.videoId) || '';
        if (!vid && r.overlay && r.overlay.musicItemThumbnailOverlayRenderer) {
          var ep = r.overlay.musicItemThumbnailOverlayRenderer.content &&
                   r.overlay.musicItemThumbnailOverlayRenderer.content.musicPlayButtonRenderer &&
                   r.overlay.musicItemThumbnailOverlayRenderer.content.musicPlayButtonRenderer.playNavigationEndpoint;
          if (ep && ep.watchEndpoint) vid = ep.watchEndpoint.videoId || '';
        }
        if (vid && !seen[vid]) {
          seen[vid] = true;
          var title = runsText(r.flexColumns[0].musicResponsiveListItemFlexColumnRenderer && r.flexColumns[0].musicResponsiveListItemFlexColumnRenderer.text);
          var artist = '', album = '', dur = 0;
          if (r.flexColumns[1]) {
            var sub = runsText(r.flexColumns[1].musicResponsiveListItemFlexColumnRenderer && r.flexColumns[1].musicResponsiveListItemFlexColumnRenderer.text);
            var parts = sub.split('•').map(function(x){ return x.trim(); }).filter(Boolean);
            var filtered = parts.filter(function(p){ return !/^(Song|Video|Single|EP|Album)$/i.test(p); });
            if (filtered.length > 0) artist = filtered[0];
            if (filtered.length > 1 && !/^\d+:\d+$/.test(filtered[1])) album = filtered[1];
            for (var k = 0; k < parts.length; k++) {
              if (/^\d+:\d+(:\d+)?$/.test(parts[k])) dur = parseDur(parts[k]);
            }
          }
          var thumbs = r.thumbnail && r.thumbnail.musicThumbnailRenderer && r.thumbnail.musicThumbnailRenderer.thumbnail && r.thumbnail.musicThumbnailRenderer.thumbnail.thumbnails;
          var cover = (Array.isArray(thumbs) && thumbs.length > 0) ? (thumbs[thumbs.length - 1].url || '') : '';
          if (title) out.push({ id: vid, title: title, artist: artist, album: album, durationSec: dur, coverUrl: cover });
        }
      }
      var keys = Object.keys(node);
      for (var j = 0; j < keys.length; j++) walk(node[keys[j]]);
    }
    walk(root);
    return JSON.stringify(out.slice(0, 20));
  } catch (e) {
    return '[]';
  }
})
)JS";
    JSValue fn = JS_Eval(vm.ctx, kYtSearchParser, strlen(kYtSearchParser), "<yt-search>", JS_EVAL_TYPE_GLOBAL);
    JSValue arg = JS_NewStringLen(vm.ctx, resp.body.data(), resp.body.size());
    JSValue res = JS_Call(vm.ctx, fn, JS_UNDEFINED, 1, &arg);
    std::string jsonOut = jsValToStdString(vm.ctx, res);
    JS_FreeValue(vm.ctx, res);
    JS_FreeValue(vm.ctx, arg);
    JS_FreeValue(vm.ctx, fn);

    JSValue arr = JS_ParseJSON(vm.ctx, jsonOut.data(), jsonOut.size(), "<yt-arr>");
    if (JS_IsArray(arr)) {
        JSValue lenV = JS_GetPropertyStr(vm.ctx, arr, "length");
        int32_t len = 0;
        JS_ToInt32(vm.ctx, &len, lenV);
        JS_FreeValue(vm.ctx, lenV);
        for (int32_t i = 0; i < len; ++i) {
            JSValue item = JS_GetPropertyUint32(vm.ctx, arr, static_cast<uint32_t>(i));
            if (JS_IsObject(item)) {
                ExtTrack tr;
                tr.id = jsonGetStr(vm.ctx, item, "id");
                tr.title = jsonGetStr(vm.ctx, item, "title");
                tr.artist = jsonGetStr(vm.ctx, item, "artist");
                tr.album = jsonGetStr(vm.ctx, item, "album");
                tr.coverUrl = jsonGetStr(vm.ctx, item, "coverUrl");
                tr.durationSec = jsonGetInt(vm.ctx, item, "durationSec", 0);
                tr.externalUrl = "https://music.youtube.com/watch?v=" + tr.id;
                tr.sourceExtId = "builtin.ytmusic";
                if (!tr.id.empty() && !tr.title.empty()) tracks.push_back(std::move(tr));
            }
            JS_FreeValue(vm.ctx, item);
        }
    }
    JS_FreeValue(vm.ctx, arr);
    return tracks;
}

static std::string sha1Hex(const std::string& input) {
    uint32_t h0 = 0x67452301, h1 = 0xEFCDAB89, h2 = 0x98BADCFE, h3 = 0x10325476, h4 = 0xC3D2E1F0;
    std::vector<uint8_t> msg(input.begin(), input.end());
    uint64_t bitLen = uint64_t(msg.size()) * 8ULL;
    msg.push_back(0x80);
    while ((msg.size() % 64) != 56) msg.push_back(0x00);
    for (int i = 7; i >= 0; --i) msg.push_back(uint8_t((bitLen >> (i * 8)) & 0xFF));

    auto rotl = [](uint32_t v, int n) { return (v << n) | (v >> (32 - n)); };
    for (size_t off = 0; off < msg.size(); off += 64) {
        uint32_t w[80]{};
        for (int i = 0; i < 16; ++i) {
            w[i] = (uint32_t(msg[off + i * 4]) << 24) | (uint32_t(msg[off + i * 4 + 1]) << 16) |
                   (uint32_t(msg[off + i * 4 + 2]) << 8) | uint32_t(msg[off + i * 4 + 3]);
        }
        for (int i = 16; i < 80; ++i) w[i] = rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; ++i) {
            uint32_t f = 0, k = 0;
            if (i < 20) { f = (b & c) | ((~b) & d); k = 0x5A827999; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6; }
            uint32_t temp = rotl(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rotl(b, 30); b = a; a = temp;
        }
        h0 += a; h1 += b; h2 += c; h3 += d; h4 += e;
    }
    char buf[41]{};
    snprintf(buf, sizeof(buf), "%08x%08x%08x%08x%08x", h0, h1, h2, h3, h4);
    return std::string(buf, 40);
}

static std::string makeSapisidHash(const std::string& cookie, const std::string& origin) {
    auto extract = [&](const char* key) -> std::string {
        std::string k = std::string(key) + "=";
        size_t pos = cookie.find(k);
        if (pos == std::string::npos) return {};
        pos += k.size();
        size_t end = cookie.find(';', pos);
        return trimCookieStr(end == std::string::npos ? cookie.substr(pos) : cookie.substr(pos, end - pos));
    };
    std::string sapisid = extract("__Secure-3PAPISID");
    if (sapisid.empty()) sapisid = extract("SAPISID");
    if (sapisid.empty()) return {};
    long long ts = static_cast<long long>(std::time(nullptr));
    std::string raw = std::to_string(ts) + " " + sapisid + " " + origin;
    return "SAPISIDHASH " + std::to_string(ts) + "_" + sha1Hex(raw);
}

ExtDownloadResult ExtensionHost::resolveYouTubeMusicDirect(const std::string& videoId) const {
    ExtDownloadResult out;
    if (videoId.empty()) {
        out.error = "Missing YouTube videoId";
        return out;
    }

    struct ClientCfg {
        const char* bodyFmt;
        const char* ua;
    };
    static const ClientCfg kClients[] = {
        {
            "{\"context\":{\"client\":{\"clientName\":\"IOS\",\"clientVersion\":\"19.45.4\",\"deviceMake\":\"Apple\",\"deviceModel\":\"iPhone16,2\",\"osName\":\"iPhone\",\"osVersion\":\"18.1.0.22B83\",\"hl\":\"en\",\"gl\":\"US\"}},\"videoId\":\"",
            "com.google.ios.youtube/19.45.4 (iPhone16,2; U; CPU iOS 18_1_0 like Mac OS X)"
        },
        {
            "{\"context\":{\"client\":{\"clientName\":\"ANDROID_VR\",\"clientVersion\":\"1.60.19\",\"deviceMake\":\"Oculus\",\"deviceModel\":\"Quest 3\",\"osName\":\"Android\",\"osVersion\":\"14\",\"androidSdkVersion\":34,\"hl\":\"en\",\"gl\":\"US\"}},\"videoId\":\"",
            "com.google.android.apps.youtube.vr.oculus/1.60.19 (Linux; U; Android 14; Quest 3 Build/UKQ1.231003.002) gzip"
        }
    };

    static const char* kYtPlayerParser = R"JS(
(function(raw) {
  try {
    var d = JSON.parse(raw);
    var sd = d.streamingData || {};
    var fmts = (sd.adaptiveFormats || []).concat(sd.formats || []);
    var audio = fmts.filter(function(f) {
      return f && f.url && typeof f.mimeType === 'string' && f.mimeType.indexOf('audio/') === 0;
    });
    if (audio.length === 0) {
      var reason = (d.playabilityStatus && (d.playabilityStatus.reason || d.playabilityStatus.status)) || 'No audio stream';
      return JSON.stringify({ ok: false, error: reason });
    }
    audio.sort(function(a, b) {
      return (b.bitrate || b.averageBitrate || 0) - (a.bitrate || a.averageBitrate || 0);
    });
    var best = audio[0];
    var kbps = Math.round((best.bitrate || best.averageBitrate || 0) / 1000);
    return JSON.stringify({
      ok: true,
      url: best.url,
      mimeType: best.mimeType || 'audio/mp4',
      quality: kbps > 0 ? (kbps + ' kbps') : 'best'
    });
  } catch (e) {
    return JSON.stringify({ ok: false, error: String(e) });
  }
})
)JS";

    for (const auto& c : kClients) {
        ExtHttpRequest req;
        req.method = "POST";
        req.url = "https://www.youtube.com/youtubei/v1/player?prettyPrint=false";
        req.timeoutMs = 20000;
        req.headers = {
            {"Content-Type", "application/json"},
            {"User-Agent", c.ua},
            {"Origin", "https://music.youtube.com"},
            {"Referer", "https://music.youtube.com/"}
        };
        std::string ck = youtubeCookie();
        if (!ck.empty()) {
            req.headers.emplace_back("Cookie", ck);
            std::string auth = makeSapisidHash(ck, "https://music.youtube.com");
            if (!auth.empty()) {
                req.headers.emplace_back("Authorization", auth);
                req.headers.emplace_back("X-Goog-AuthUser", "0");
            }
        }
        req.body = std::string(c.bodyFmt) + videoId + "\",\"contentCheckOk\":true,\"racyCheckOk\":true}";
        ExtHttpResponse resp = performHttp(req);
        if (!resp.ok() || resp.body.empty()) {
            out.error = resp.error.empty() ? ("YouTube HTTP " + std::to_string(resp.status)) : resp.error;
            continue;
        }
        JsVm vm;
        if (!vm.valid()) continue;
        JSValue fn = JS_Eval(vm.ctx, kYtPlayerParser, strlen(kYtPlayerParser), "<yt-player>", JS_EVAL_TYPE_GLOBAL);
        JSValue arg = JS_NewStringLen(vm.ctx, resp.body.data(), resp.body.size());
        JSValue res = JS_Call(vm.ctx, fn, JS_UNDEFINED, 1, &arg);
        std::string jsonOut = jsValToStdString(vm.ctx, res);
        JS_FreeValue(vm.ctx, res);
        JS_FreeValue(vm.ctx, arg);
        JS_FreeValue(vm.ctx, fn);

        JSValue obj = JS_ParseJSON(vm.ctx, jsonOut.data(), jsonOut.size(), "<yt-res>");
        if (JS_IsObject(obj)) {
            bool ok = jsonGetBool(vm.ctx, obj, "ok", false);
            if (ok) {
                out.ok = true;
                out.url = jsonGetStr(vm.ctx, obj, "url");
                out.mimeType = jsonGetStr(vm.ctx, obj, "mimeType");
                out.quality = jsonGetStr(vm.ctx, obj, "quality");
                out.headers = {{"User-Agent", c.ua}};
                if (!ck.empty()) out.headers.emplace_back("Cookie", ck);
                JS_FreeValue(vm.ctx, obj);
                return out;
            }
            out.error = jsonGetStr(vm.ctx, obj, "error");
        }
        JS_FreeValue(vm.ctx, obj);
    }
    if (out.error.find("bot") != std::string::npos ||
        out.error.find("LOGIN_REQUIRED") != std::string::npos ||
        out.error.find("Sign in") != std::string::npos) {
        out.error = "YouTube Music yêu cầu xác thực không phải bot — hãy vào Cài đặt → Xác thực YouTube Music";
    } else if (out.error.empty()) {
        out.error = "Không lấy được luồng nhạc YouTube Music";
    }
    return out;
}

ExtDownloadResult ExtensionHost::resolveDownload(const std::string& extId,
                                                 const ExtTrack& track) const {
    ExtDownloadResult out;
    if (extId == "builtin.ytmusic") {
        out = resolveYouTubeMusicDirect(track.id);
    } else {
    auto all = listExtensions();
    const ExtensionInfo* target = nullptr;
    std::string san = sanitizeExtId(extId);
    for (const auto& e : all) {
        if (e.id == extId || e.id == san) { target = &e; break; }
    }
    if (!target) {
        out.error = "Extension not found";
        return out;
    }

    std::string argsJson;
    {
        JsVm vm;
        if (!vm.valid()) return out;
        JSValue obj = JS_NewObject(vm.ctx);
        JS_SetPropertyStr(vm.ctx, obj, "id", JS_NewStringLen(vm.ctx, track.id.data(), track.id.size()));
        JS_SetPropertyStr(vm.ctx, obj, "title", JS_NewStringLen(vm.ctx, track.title.data(), track.title.size()));
        JS_SetPropertyStr(vm.ctx, obj, "artist", JS_NewStringLen(vm.ctx, track.artist.data(), track.artist.size()));
        JS_SetPropertyStr(vm.ctx, obj, "album", JS_NewStringLen(vm.ctx, track.album.data(), track.album.size()));
        JS_SetPropertyStr(vm.ctx, obj, "externalUrl", JS_NewStringLen(vm.ctx, track.externalUrl.data(), track.externalUrl.size()));
        argsJson = serializeKvJson(vm.ctx, obj);
        JS_FreeValue(vm.ctx, obj);
    }

    std::string resJson, err;
    if (!runExtensionMethod(*target, "download", argsJson, resJson, err)) {
        out.error = err;
        return out;
    }

    JsVm vm;
    if (!vm.valid()) return out;
    JSValue root = JS_ParseJSON(vm.ctx, resJson.data(), resJson.size(), "<dl-res>");
    if (JS_IsException(root) || !JS_IsObject(root)) {
        out.error = "Invalid resolveDownload response";
        if (JS_IsException(root)) JS_FreeValue(vm.ctx, JS_GetException(vm.ctx));
        JS_FreeValue(vm.ctx, root);
        return out;
    }

    out.ok = jsonGetBool(vm.ctx, root, "ok", false);
    out.url = jsonGetStr(vm.ctx, root, "url");
    out.mimeType = jsonGetStr(vm.ctx, root, "mimeType");
    out.quality = jsonGetStr(vm.ctx, root, "quality");
    out.error = jsonGetStr(vm.ctx, root, "error");

    JSValue hdrs = JS_GetPropertyStr(vm.ctx, root, "headers");
    if (JS_IsObject(hdrs)) {
        JSPropertyEnum* props = nullptr;
        uint32_t plen = 0;
        if (JS_GetOwnPropertyNames(vm.ctx, &props, &plen, hdrs,
                                   JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) == 0) {
            for (uint32_t i = 0; i < plen; ++i) {
                const char* k = JS_AtomToCString(vm.ctx, props[i].atom);
                if (k) {
                    JSValue v = JS_GetProperty(vm.ctx, hdrs, props[i].atom);
                    out.headers.emplace_back(k, jsValToStdString(vm.ctx, v));
                    JS_FreeValue(vm.ctx, v);
                    JS_FreeCString(vm.ctx, k);
                }
            }
            JS_FreePropertyEnum(vm.ctx, props, plen);
        }
    }
    JS_FreeValue(vm.ctx, hdrs);
    JS_FreeValue(vm.ctx, root);
    if (out.ok && out.url.empty()) out.ok = false;
    } // end else (external extension)
    if (!out.ok) return out;

    // Tải trước stream trực tuyến về bộ nhớ đệm cục bộ để tránh lỗi BASS_StreamCreateURL / header / CORS / seeking
    const bool isRemote = (out.url.rfind("http://", 0) == 0 || out.url.rfind("https://", 0) == 0);
    if (isRemote && !storageRoot_.empty()) {
        std::string cacheDir = joinPath(storageRoot_, "_stream_cache");
        ensureDirRecursive(cacheDir);

        std::string key = extId + "|" + (track.id.empty() ? out.url : track.id) + "|" + out.quality;
        uint64_t h = 14695981039346656037ULL;
        for (unsigned char c : key) {
            h ^= c;
            h *= 1099511628211ULL;
        }
        char hexBuf[32]{};
        snprintf(hexBuf, sizeof(hexBuf), "%016llx", static_cast<unsigned long long>(h));
        std::string baseName = std::string("tr_") + hexBuf;

        static const char* kExts[] = { ".flac", ".m4a", ".webm", ".ogg", ".opus", ".mp3", ".wav" };
        for (const char* ext : kExts) {
            std::string cand = joinPath(cacheDir, baseName + ext);
            if (fileExists(cand)) {
                out.url = cand;
                return out;
            }
        }

        ExtHttpRequest dlReq;
        dlReq.method = "GET";
        dlReq.url = out.url;
        dlReq.timeoutMs = 120000;
        dlReq.headers = out.headers;
        bool hasUa = false;
        for (const auto& kv : dlReq.headers) {
            std::string kl = kv.first;
            for (char& ch : kl) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (kl == "user-agent") { hasUa = true; break; }
        }
        if (!hasUa) {
            dlReq.headers.emplace_back("User-Agent",
                "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0.0.0 Safari/537.36");
        }

        ExtHttpResponse resp = performHttp(dlReq);
        if (!resp.ok() || resp.rawBytes.empty()) {
            out.ok = false;
            out.error = resp.error.empty()
                ? ("Không tải được nhạc trực tuyến (HTTP " + std::to_string(resp.status) + ")")
                : resp.error;
            return out;
        }

        std::string ext = ".m4a";
        const auto& b = resp.rawBytes;
        if (b.size() >= 4 && b[0] == 'f' && b[1] == 'L' && b[2] == 'a' && b[3] == 'C') {
            ext = ".flac";
        } else if (b.size() >= 4 && b[0] == 'O' && b[1] == 'g' && b[2] == 'g' && b[3] == 'S') {
            ext = ".ogg";
        } else if (b.size() >= 4 && b[0] == 'R' && b[1] == 'I' && b[2] == 'F' && b[3] == 'F') {
            ext = ".wav";
        } else if (b.size() >= 4 && b[0] == 0x1A && b[1] == 0x45 && b[2] == 0xDF && b[3] == 0xA3) {
            ext = ".webm";
        } else if ((b.size() >= 3 && b[0] == 'I' && b[1] == 'D' && b[2] == '3') ||
                   (b.size() >= 2 && b[0] == 0xFF && (b[1] & 0xE0) == 0xE0)) {
            ext = ".mp3";
        } else if (b.size() >= 8 && b[4] == 'f' && b[5] == 't' && b[6] == 'y' && b[7] == 'p') {
            ext = ".m4a";
        } else {
            std::string contentType;
            for (const auto& kv : resp.headers) {
                std::string kl = kv.first;
                for (char& ch : kl) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (kl == "content-type") { contentType = kv.second; break; }
            }
            std::string hint = out.mimeType + " " + contentType;
            for (char& ch : hint) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (hint.find("flac") != std::string::npos) ext = ".flac";
            else if (hint.find("webm") != std::string::npos) ext = ".webm";
            else if (hint.find("opus") != std::string::npos) ext = ".opus";
            else if (hint.find("ogg") != std::string::npos) ext = ".ogg";
            else if (hint.find("mpeg") != std::string::npos || hint.find("mp3") != std::string::npos) ext = ".mp3";
            else if (hint.find("wav") != std::string::npos) ext = ".wav";
        }

        std::string localPath = joinPath(cacheDir, baseName + ext);
        if (!writeFileBytes(localPath, b.data(), b.size())) {
            out.ok = false;
            out.error = "Không thể ghi tệp đệm âm thanh";
            return out;
        }
        out.url = localPath;
    }
    return out;
}

ExtLyricsResult ExtensionHost::fetchLyrics(const std::string& extId,
                                           const std::string& title,
                                           const std::string& artist,
                                           const std::string& trackId) const {
    ExtLyricsResult out;
    std::vector<ExtensionInfo> candidates;
    for (const auto& e : listExtensions()) {
        if (!e.enabled || !e.hasLyrics) continue;
        if (extId.empty() || e.id == extId || e.id == sanitizeExtId(extId)) {
            candidates.push_back(e);
        }
    }
    if (candidates.empty()) {
        out.error = "No lyrics extension active";
        return out;
    }

    std::string argsJson;
    {
        JsVm vm;
        if (!vm.valid()) return out;
        JSValue obj = JS_NewObject(vm.ctx);
        JS_SetPropertyStr(vm.ctx, obj, "id", JS_NewStringLen(vm.ctx, trackId.data(), trackId.size()));
        JS_SetPropertyStr(vm.ctx, obj, "title", JS_NewStringLen(vm.ctx, title.data(), title.size()));
        JS_SetPropertyStr(vm.ctx, obj, "artist", JS_NewStringLen(vm.ctx, artist.data(), artist.size()));
        argsJson = serializeKvJson(vm.ctx, obj);
        JS_FreeValue(vm.ctx, obj);
    }

    for (const auto& ext : candidates) {
        std::string resJson, err;
        if (!runExtensionMethod(ext, "lyrics", argsJson, resJson, err)) {
            out.error = err;
            continue;
        }
        JsVm vm;
        if (!vm.valid()) continue;
        JSValue root = JS_ParseJSON(vm.ctx, resJson.data(), resJson.size(), "<lyrics-res>");
        if (!JS_IsException(root) && JS_IsObject(root)) {
            if (jsonGetBool(vm.ctx, root, "ok", false)) {
                out.ok = true;
                out.syncedLrc = jsonGetStr(vm.ctx, root, "syncedLrc");
                out.plainText = jsonGetStr(vm.ctx, root, "plainText");
                out.error.clear();
                JS_FreeValue(vm.ctx, root);
                return out;
            }
            out.error = jsonGetStr(vm.ctx, root, "error");
        } else if (JS_IsException(root)) {
            JS_FreeValue(vm.ctx, JS_GetException(vm.ctx));
        }
        JS_FreeValue(vm.ctx, root);
    }
    return out;
}

bool ExtensionHost::handleUrl(const std::string& url,
                              ExtTrack* trackOut,
                              ExtDownloadResult* downloadOut) const {
    std::string argsJson;
    {
        JsVm vm;
        if (!vm.valid()) return false;
        JSValue obj = JS_NewObject(vm.ctx);
        JS_SetPropertyStr(vm.ctx, obj, "url", JS_NewStringLen(vm.ctx, url.data(), url.size()));
        argsJson = serializeKvJson(vm.ctx, obj);
        JS_FreeValue(vm.ctx, obj);
    }

    for (const auto& ext : listExtensions()) {
        if (!ext.enabled) continue;
        std::string resJson, err;
        if (!runExtensionMethod(ext, "handleUrl", argsJson, resJson, err)) continue;

        JsVm vm;
        if (!vm.valid()) continue;
        JSValue root = JS_ParseJSON(vm.ctx, resJson.data(), resJson.size(), "<handle-url>");
        bool matched = false;
        if (!JS_IsException(root) && JS_IsObject(root) && jsonGetBool(vm.ctx, root, "ok", false)) {
            JSValue data = JS_GetPropertyStr(vm.ctx, root, "data");
            if (JS_IsObject(data)) {
                matched = true;
                if (trackOut) {
                    trackOut->id = jsonGetStr(vm.ctx, data, "id");
                    trackOut->title = jsonGetStr(vm.ctx, data, "title");
                    if (trackOut->title.empty()) trackOut->title = jsonGetStr(vm.ctx, data, "name");
                    trackOut->artist = jsonGetStr(vm.ctx, data, "artist");
                    trackOut->coverUrl = jsonGetStr(vm.ctx, data, "coverUrl");
                    trackOut->externalUrl = url;
                    trackOut->sourceExtId = ext.id;
                }
                if (downloadOut) {
                    downloadOut->url = jsonGetStr(vm.ctx, data, "url");
                    if (downloadOut->url.empty()) downloadOut->url = jsonGetStr(vm.ctx, data, "streamUrl");
                    downloadOut->ok = !downloadOut->url.empty();
                    downloadOut->quality = jsonGetStr(vm.ctx, data, "quality");
                }
            }
            JS_FreeValue(vm.ctx, data);
        } else if (JS_IsException(root)) {
            JS_FreeValue(vm.ctx, JS_GetException(vm.ctx));
        }
        JS_FreeValue(vm.ctx, root);
        if (matched) return true;
    }
    return false;
}
