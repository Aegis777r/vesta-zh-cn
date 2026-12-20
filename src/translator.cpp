#include "translator.h"

#include <algorithm>
#include <cwctype>

Translator g_translator;

extern std::wstring GetSelfDllDirectory();

namespace {

std::wstring Utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), len);
    return out;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
    return out;
}

std::wstring ToLower(const std::wstring& s) {
    std::wstring r = s;
    for (auto& ch : r) ch = static_cast<wchar_t>(towlower(ch));
    return r;
}

std::wstring Trim(const std::wstring& s) {
    size_t a = 0;
    while (a < s.size() && iswspace(s[a])) ++a;
    size_t b = s.size();
    while (b > a && iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

bool IsAsciiOnlyAndLong(const std::wstring& s) {
    return s.size() > 38;
}

bool EndsWithSentencePunct(const std::wstring& s) {
    if (s.empty()) return false;
    wchar_t c = s.back();
    return c == L'.' || c == L'!' || c == L'?';
}

bool HasLetters(const std::wstring& s) {
    for (wchar_t c : s) {
        if ((c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z')) return true;
    }
    return false;
}

bool LooksLikeFilenameOrPath(const std::wstring& s) {
    if (s.find(L'\\') != std::wstring::npos || s.find(L':') == 1) return true;
    if (s.find(L"http://") == 0 || s.find(L"https://") == 0) return true;
    return false;
}

// ---------- Minimal UTF-8 JSON parser ----------
struct JsonValue {
    enum Type { Null, Bool, String, Object, Array } type = Null;
    bool boolVal = false;
    std::string strVal;
    std::unordered_map<std::string, JsonValue> objVal;
    std::vector<JsonValue> arrVal;
};

class JsonParser {
public:
    explicit JsonParser(const std::string& src) : s_(src) {}

    bool Parse(JsonValue& out) {
        SkipWs();
        if (!ParseValue(out)) return false;
        return true;
    }

private:
    void SkipWs() {
        while (pos_ < s_.size()) {
            unsigned char c = static_cast<unsigned char>(s_[pos_]);
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++pos_;
            else break;
        }
    }

    static void AppendUtf8(std::string& out, unsigned int cp) {
        if (cp <= 0x7F) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0x10FFFF) {
            out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    bool ParseHex4(unsigned int& val) {
        if (pos_ + 4 > s_.size()) return false;
        val = 0;
        for (int i = 0; i < 4; ++i) {
            char c = s_[pos_++];
            val <<= 4;
            if (c >= '0' && c <= '9') val |= static_cast<unsigned int>(c - '0');
            else if (c >= 'a' && c <= 'f') val |= static_cast<unsigned int>(10 + c - 'a');
            else if (c >= 'A' && c <= 'F') val |= static_cast<unsigned int>(10 + c - 'A');
            else return false;
        }
        return true;
    }

    bool ParseString(std::string& out) {
        SkipWs();
        if (pos_ >= s_.size() || s_[pos_] != '"') return false;
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            char c = s_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= s_.size()) return false;
                char e = s_[pos_++];
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        unsigned int cp = 0;
                        if (!ParseHex4(cp)) return false;
                        if (cp >= 0xD800 && cp <= 0xDBFF && pos_ + 2 <= s_.size() && s_[pos_] == '\\' && s_[pos_ + 1] == 'u') {
                            pos_ += 2;
                            unsigned int lo = 0;
                            if (!ParseHex4(lo)) return false;
                            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                                cp = 0x10000 + (((cp - 0xD800) << 10) | (lo - 0xDC00));
                            }
                        }
                        AppendUtf8(out, cp);
                        break;
                    }
                    default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool ParseObject(JsonValue& out) {
        out.type = JsonValue::Object;
        ++pos_; // skip '{'
        SkipWs();
        if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; return true; }
        while (pos_ < s_.size()) {
            std::string key;
            if (!ParseString(key)) return false;
            SkipWs();
            if (pos_ >= s_.size() || s_[pos_] != ':') return false;
            ++pos_;
            JsonValue val;
            if (!ParseValue(val)) return false;
            out.objVal[std::move(key)] = std::move(val);
            SkipWs();
            if (pos_ >= s_.size()) return false;
            if (s_[pos_] == ',') { ++pos_; SkipWs(); continue; }
            if (s_[pos_] == '}') { ++pos_; return true; }
            return false;
        }
        return false;
    }

    bool ParseArray(JsonValue& out) {
        out.type = JsonValue::Array;
        ++pos_; // skip '['
        SkipWs();
        if (pos_ < s_.size() && s_[pos_] == ']') { ++pos_; return true; }
        while (pos_ < s_.size()) {
            JsonValue val;
            if (!ParseValue(val)) return false;
            out.arrVal.push_back(std::move(val));
            SkipWs();
            if (pos_ >= s_.size()) return false;
            if (s_[pos_] == ',') { ++pos_; SkipWs(); continue; }
            if (s_[pos_] == ']') { ++pos_; return true; }
            return false;
        }
        return false;
    }

    bool ParseValue(JsonValue& out) {
        SkipWs();
        if (pos_ >= s_.size()) return false;
        char c = s_[pos_];
        if (c == '"') {
            out.type = JsonValue::String;
            return ParseString(out.strVal);
        }
        if (c == '{') return ParseObject(out);
        if (c == '[') return ParseArray(out);
        if (s_.compare(pos_, 4, "true") == 0) { pos_ += 4; out.type = JsonValue::Bool; out.boolVal = true; return true; }
        if (s_.compare(pos_, 5, "false") == 0) { pos_ += 5; out.type = JsonValue::Bool; out.boolVal = false; return true; }
        if (s_.compare(pos_, 4, "null") == 0) { pos_ += 4; out.type = JsonValue::Null; return true; }
        // Skip number if any
        if (c == '-' || (c >= '0' && c <= '9')) {
            out.type = JsonValue::Null;
            while (pos_ < s_.size() && (std::string("0123456789+-.eE").find(s_[pos_]) != std::string::npos)) ++pos_;
            return true;
        }
        return false;
    }

    const std::string& s_;
    size_t pos_ = 0;
};

std::string ReadWholeFile(const std::wstring& path) {
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return {};
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(hFile, &size) || size.QuadPart <= 0 || size.QuadPart > 16 * 1024 * 1024) {
        CloseHandle(hFile);
        return {};
    }
    std::string buf(static_cast<size_t>(size.QuadPart), '\0');
    DWORD total = 0;
    while (total < buf.size()) {
        DWORD chunk = 0;
        if (!ReadFile(hFile, buf.data() + total, static_cast<DWORD>(buf.size() - total), &chunk, nullptr) || chunk == 0) break;
        total += chunk;
    }
    CloseHandle(hFile);
    buf.resize(total);
    // Strip UTF-8 BOM if present
    if (buf.size() >= 3 && static_cast<unsigned char>(buf[0]) == 0xEF &&
        static_cast<unsigned char>(buf[1]) == 0xBB && static_cast<unsigned char>(buf[2]) == 0xBF) {
        buf.erase(0, 3);
    }
    return buf;
}

INIT_ONCE g_initOnce = INIT_ONCE_STATIC_INIT;

BOOL CALLBACK InitTranslatorOnce(PINIT_ONCE, PVOID, PVOID*) {
    g_translator.Init(GetSelfDllDirectory());
    return TRUE;
}

} // namespace

void EnsureTranslatorInitialized() {
    InitOnceExecuteOnce(&g_initOnce, InitTranslatorOnce, nullptr, nullptr);
}

Translator::Translator() {
    InitializeCriticalSection(&m_cs);
}

Translator::~Translator() {
    DeleteCriticalSection(&m_cs);
}

void Translator::Init(const std::wstring& dllDir) {
    EnterCriticalSection(&m_cs);
    if (!m_initialized) {
        m_dllDir = dllDir;
        if (!m_dllDir.empty() && m_dllDir.back() != L'\\') m_dllDir.push_back(L'\\');
        m_iniPath = m_dllDir + L"vesta_i18n.ini";
        m_dictPath = m_dllDir + L"vesta_zh_cn.json";
        m_logPath = m_dllDir + L"vesta_untranslated.log";
        LoadConfig();
        LoadDictionary();
        m_initialized = true;
    }
    LeaveCriticalSection(&m_cs);
}

void Translator::LoadConfig() {
    wchar_t langBuf[32] = {};
    GetPrivateProfileStringW(L"General", L"Language", L"zh", langBuf, 32, m_iniPath.c_str());
    std::wstring lang = ToLower(Trim(langBuf));
    m_isChinese = (lang != L"en" && lang != L"english" && lang != L"0");

    int logFlag = GetPrivateProfileIntW(L"General", L"LogUntranslated", 0, m_iniPath.c_str());
    m_logUntranslated = (logFlag != 0);

    // Ensure INI exists on first run so user sees saved default.
    DWORD attr = GetFileAttributesW(m_iniPath.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) {
        WritePrivateProfileStringW(L"General", L"Language", m_isChinese ? L"zh" : L"en", m_iniPath.c_str());
        WritePrivateProfileStringW(L"General", L"LogUntranslated", L"0", m_iniPath.c_str());
    }
}

void Translator::SaveConfig() {
    WritePrivateProfileStringW(L"General", L"Language", m_isChinese ? L"zh" : L"en", m_iniPath.c_str());
}

void Translator::LoadDictionary() {
    m_exact.clear();
    m_lower.clear();
    m_patterns.clear();

    std::string raw = ReadWholeFile(m_dictPath);
    if (raw.empty()) return;

    JsonParser parser(raw);
    JsonValue root;
    if (!parser.Parse(root) || root.type != JsonValue::Object) return;

    auto itEntries = root.objVal.find("entries");
    if (itEntries != root.objVal.end() && itEntries->second.type == JsonValue::Object) {
        for (const auto& kv : itEntries->second.objVal) {
            std::wstring key = Utf8ToWide(kv.first);
            if (key.empty()) continue;
            DictEntry e;
            if (kv.second.type == JsonValue::String) {
                e.zh = Utf8ToWide(kv.second.strVal);
            } else if (kv.second.type == JsonValue::Object) {
                auto iz = kv.second.objVal.find("zh");
                if (iz != kv.second.objVal.end() && iz->second.type == JsonValue::String) {
                    e.zh = Utf8ToWide(iz->second.strVal);
                }
                auto ib = kv.second.objVal.find("bi");
                if (ib != kv.second.objVal.end() && ib->second.type == JsonValue::String) {
                    e.bi = Utf8ToWide(ib->second.strVal);
                }
                auto inb = kv.second.objVal.find("no_bi");
                if (inb != kv.second.objVal.end() && inb->second.type == JsonValue::Bool) {
                    e.noBi = inb->second.boolVal;
                }
            } else {
                continue;
            }
            if (e.zh.empty()) continue;
            m_exact[key] = e;
            std::wstring lo = ToLower(key);
            if (m_lower.find(lo) == m_lower.end()) {
                m_lower[lo] = e;
            }
        }
    }

    auto itPat = root.objVal.find("patterns");
    if (itPat != root.objVal.end() && itPat->second.type == JsonValue::Array) {
        for (const auto& item : itPat->second.arrVal) {
            if (item.type != JsonValue::Object) continue;
            auto ip = item.objVal.find("prefix");
            auto iz = item.objVal.find("zh_prefix");
            if (ip != item.objVal.end() && ip->second.type == JsonValue::String &&
                iz != item.objVal.end() && iz->second.type == JsonValue::String) {
                PatternRule r;
                r.prefix = Utf8ToWide(ip->second.strVal);
                r.zhPrefix = Utf8ToWide(iz->second.strVal);
                if (!r.prefix.empty() && !r.zhPrefix.empty()) {
                    m_patterns.push_back(std::move(r));
                }
            }
        }
    }
}

bool Translator::ToggleChinese() {
    EnterCriticalSection(&m_cs);
    m_isChinese = !m_isChinese;
    SaveConfig();
    bool now = m_isChinese;
    LeaveCriticalSection(&m_cs);
    return now;
}

void Translator::SetChinese(bool zh) {
    EnterCriticalSection(&m_cs);
    m_isChinese = zh;
    SaveConfig();
    LeaveCriticalSection(&m_cs);
}

std::wstring Translator::GetToggleButtonLabel() const {
    return m_isChinese ? L"[切换英文]" : L"[一键汉化]";
}

void Translator::LogUntranslated(const std::wstring& text) {
    if (!m_logUntranslated || text.empty() || text.size() > 140) return;
    if (!HasLetters(text) || LooksLikeFilenameOrPath(text)) return;
    if (m_logged.count(text)) return;
    m_logged.insert(text);

    HANDLE hFile = CreateFileW(m_logPath.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return;
    std::string line = WideToUtf8(text) + "\r\n";
    DWORD written = 0;
    WriteFile(hFile, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
    CloseHandle(hFile);
}

bool Translator::LookupBase(const std::wstring& base, DictEntry& out) const {
    auto it = m_exact.find(base);
    if (it != m_exact.end()) {
        out = it->second;
        return true;
    }
    auto itl = m_lower.find(ToLower(base));
    if (itl != m_lower.end()) {
        out = itl->second;
        return true;
    }
    return false;
}

std::wstring Translator::FormatEntry(const DictEntry& e, const std::wstring& baseEn, TranslateMode mode) const {
    if (mode == TranslateMode::Compact || mode == TranslateMode::ExactUI) {
        return e.zh;
    }
    // Bilingual mode
    if (!e.bi.empty()) return e.bi;
    if (e.noBi || IsAsciiOnlyAndLong(baseEn) || EndsWithSentencePunct(baseEn)) {
        return e.zh;
    }
    // Avoid duplicating when zh already contains the English word (e.g., "关于 VESTA" or "旋转 (r)")
    if (e.zh.find(baseEn) != std::wstring::npos) {
        return e.zh;
    }
    return e.zh + L" (" + baseEn + L")";
}

std::wstring Translator::Translate(const std::wstring& input, TranslateMode mode, bool isMenu) {
    if (!m_isChinese || input.empty()) return input;

    EnterCriticalSection(&m_cs);

    // 1. Preserve leading/trailing whitespace
    size_t leadEnd = 0;
    while (leadEnd < input.size() && (input[leadEnd] == L' ' || input[leadEnd] == L'\t')) ++leadEnd;
    size_t trailStart = input.size();
    while (trailStart > leadEnd && (input[trailStart - 1] == L' ' || input[trailStart - 1] == L'\t')) --trailStart;
    if (leadEnd >= trailStart) {
        LeaveCriticalSection(&m_cs);
        return input;
    }

    std::wstring lead = input.substr(0, leadEnd);
    std::wstring trail = input.substr(trailStart);
    std::wstring core = input.substr(leadEnd, trailStart - leadEnd);

    // 2. Split accelerator shortcut after '\t'
    std::wstring shortcut;
    size_t tabPos = core.find(L'\t');
    if (tabPos != std::wstring::npos) {
        shortcut = core.substr(tabPos);
        core = core.substr(0, tabPos);
    }

    // 3. Extract single '&' mnemonic (ignoring '&&')
    std::wstring clean;
    wchar_t mnemonic = 0;
    clean.reserve(core.size());
    for (size_t i = 0; i < core.size(); ++i) {
        if (core[i] == L'&') {
            if (i + 1 < core.size() && core[i + 1] == L'&') {
                clean.push_back(L'&');
                ++i;
            } else if (i + 1 < core.size() && mnemonic == 0) {
                mnemonic = core[i + 1];
            }
        } else {
            clean.push_back(core[i]);
        }
    }

    std::wstring cleanTrimmed = Trim(clean);
    if (cleanTrimmed.empty() || !HasLetters(cleanTrimmed)) {
        LeaveCriticalSection(&m_cs);
        return input;
    }

    // Special handling for VESTA main window title: "<filename> - VESTA" or "VESTA - <filename>"
    if (!isMenu && cleanTrimmed.size() > 8) {
        const std::wstring suffixVesta = L" - VESTA";
        if (cleanTrimmed.size() > suffixVesta.size() &&
            cleanTrimmed.compare(cleanTrimmed.size() - suffixVesta.size(), suffixVesta.size(), suffixVesta) == 0) {
            std::wstring doc = cleanTrimmed.substr(0, cleanTrimmed.size() - suffixVesta.size());
            DictEntry de;
            if (LookupBase(doc, de)) {
                std::wstring res = lead + FormatEntry(de, doc, TranslateMode::Compact) + suffixVesta + trail;
                LeaveCriticalSection(&m_cs);
                return res;
            }
            LeaveCriticalSection(&m_cs);
            return input;
        }
    }

    std::wstring result;
    bool matched = false;
    DictEntry entry;

    // 4a. Exact match on full cleaned string
    if (LookupBase(cleanTrimmed, entry)) {
        // Strip trailing '...' or ':' from baseEn in bilingual label if present so it doesn't appear inside parens twice
        std::wstring baseEn = cleanTrimmed;
        std::wstring punc;
        if (baseEn.size() > 3 && baseEn.compare(baseEn.size() - 3, 3, L"...") == 0) {
            baseEn.erase(baseEn.size() - 3);
            punc = L"...";
        } else if (!baseEn.empty() && baseEn.back() == L':') {
            baseEn.pop_back();
            // only add ASCII colon if zh doesn't already end with Chinese/ASCII colon
            if (entry.zh.empty() || (entry.zh.back() != L'：' && entry.zh.back() != L':')) {
                punc = L":";
            }
        }
        std::wstring formatted = FormatEntry(entry, baseEn, mode);
        // Avoid double "..."
        if (!punc.empty() && punc == L"..." && formatted.size() >= 3 &&
            formatted.compare(formatted.size() - 3, 3, L"...") == 0) {
            punc.clear();
        }
        result = formatted + punc;
        matched = true;
    }

    // 4b. Strip trailing '...' or ':' and lookup base
    if (!matched) {
        std::wstring base = cleanTrimmed;
        std::wstring punc;
        if (base.size() > 3 && base.compare(base.size() - 3, 3, L"...") == 0) {
            base = Trim(base.substr(0, base.size() - 3));
            punc = L"...";
        } else if (!base.empty() && base.back() == L':') {
            base = Trim(base.substr(0, base.size() - 1));
            punc = L"：";
        }
        if (!punc.empty() && LookupBase(base, entry)) {
            std::wstring formatted = FormatEntry(entry, base, mode);
            if (punc == L"：" && !formatted.empty() && (formatted.back() == L'：' || formatted.back() == L':')) {
                punc.clear();
            }
            if (punc == L"..." && formatted.size() >= 3 && formatted.compare(formatted.size() - 3, 3, L"...") == 0) {
                punc.clear();
            }
            result = formatted + punc;
            matched = true;
        }
    }

    // 4c. Dynamic prefix pattern rules
    if (!matched) {
        for (const auto& rule : m_patterns) {
            if (cleanTrimmed.size() >= rule.prefix.size() &&
                cleanTrimmed.compare(0, rule.prefix.size(), rule.prefix) == 0) {
                std::wstring rest = cleanTrimmed.substr(rule.prefix.size());
                // Avoid translating "Layer " unless followed by digit
                if (rule.prefix == L"Layer " && (rest.empty() || !iswdigit(rest[0]))) continue;
                result = rule.zhPrefix + rest;
                matched = true;
                break;
            }
        }
    }

    if (!matched) {
        if (mode != TranslateMode::ExactUI && !LooksLikeFilenameOrPath(cleanTrimmed)) {
            LogUntranslated(cleanTrimmed);
        }
        LeaveCriticalSection(&m_cs);
        return input;
    }

    // Attach mnemonic (&X) on top-level menu bar items so keyboard Alt+F / Alt+E still work
    if (isMenu && mode == TranslateMode::Compact && mnemonic != 0) {
        wchar_t up = static_cast<wchar_t>(towupper(mnemonic));
        result += L"(&";
        result.push_back(up);
        result.push_back(L')');
    }

    LeaveCriticalSection(&m_cs);
    return lead + result + shortcut + trail;
}

bool Translator::TryTranslateExactUI(const std::wstring& input, std::wstring& out) {
    if (!m_isChinese || input.size() < 2 || input.size() > 120) return false;
    std::wstring trimmed = Trim(input);
    if (trimmed.size() < 2 || !HasLetters(trimmed)) return false;

    EnterCriticalSection(&m_cs);
    DictEntry entry;
    bool hit = LookupBase(trimmed, entry);
    if (!hit && trimmed.back() == L':') {
        std::wstring base = Trim(trimmed.substr(0, trimmed.size() - 1));
        if (base.size() >= 2 && LookupBase(base, entry)) {
            std::wstring z = entry.zh;
            if (!z.empty() && z.back() != L'：' && z.back() != L':') z.push_back(L'：');
            out = z;
            LeaveCriticalSection(&m_cs);
            return true;
        }
    }
    if (hit) {
        out = entry.zh;
        LeaveCriticalSection(&m_cs);
        return true;
    }
    LeaveCriticalSection(&m_cs);
    return false;
}

std::vector<wchar_t> Translator::TranslateFileFilter(const wchar_t* filter) {
    std::vector<wchar_t> out;
    if (!filter) return out;
    const wchar_t* p = filter;
    while (*p) {
        std::wstring desc(p);
        p += desc.size() + 1;
        if (!*p) {
            out.insert(out.end(), desc.begin(), desc.end());
            out.push_back(L'\0');
            break;
        }
        std::wstring pattern(p);
        p += pattern.size() + 1;
        std::wstring tdesc = Translate(desc, TranslateMode::Compact, false);
        out.insert(out.end(), tdesc.begin(), tdesc.end());
        out.push_back(L'\0');
        out.insert(out.end(), pattern.begin(), pattern.end());
        out.push_back(L'\0');
    }
    out.push_back(L'\0');
    return out;
}
