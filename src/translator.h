#pragma once

#include <windows.h>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

enum class TranslateMode {
    Compact,    // Concise Chinese only (menu bar items, buttons, tabs, labels, status bar)
    Bilingual,  // Smart "中文 (English)" (dropdown items, dialog titles, tooltips)
    ExactUI     // Strict match for GDI text hooks (never single letters, symbols, or numbers)
};

struct DictEntry {
    std::wstring zh;
    std::wstring bi;
    bool noBi = false;
};

struct PatternRule {
    std::wstring prefix;
    std::wstring zhPrefix;
};

class Translator {
public:
    Translator();
    ~Translator();

    // Safe to call once lazily outside DllMain loader lock.
    void Init(const std::wstring& dllDir);

    bool IsChinese() const { return m_isChinese; }
    bool ToggleChinese();
    void SetChinese(bool zh);

    std::wstring GetToggleButtonLabel() const;

    // Translate text according to mode. Returns original if untranslated or in English mode.
    std::wstring Translate(const std::wstring& input, TranslateMode mode, bool isMenu = false);

    // Strictly translates only known UI dictionary entries (used by GDI ExtTextOutW/GetTextExtentPoint32W).
    bool TryTranslateExactUI(const std::wstring& input, std::wstring& out);

    // Used for translating file dialog filter pairs ("Description\0*.ext\0...\0\0").
    std::vector<wchar_t> TranslateFileFilter(const wchar_t* filter);

private:
    void LoadConfig();
    void SaveConfig();
    void LoadDictionary();
    void LogUntranslated(const std::wstring& text);

    bool LookupBase(const std::wstring& base, DictEntry& out) const;
    std::wstring FormatEntry(const DictEntry& e, const std::wstring& baseEn, TranslateMode mode) const;

    std::wstring m_dllDir;
    std::wstring m_iniPath;
    std::wstring m_dictPath;
    std::wstring m_logPath;

    bool m_initialized = false;
    bool m_isChinese = true;
    bool m_logUntranslated = false;

    mutable CRITICAL_SECTION m_cs;
    std::unordered_map<std::wstring, DictEntry> m_exact;
    std::unordered_map<std::wstring, DictEntry> m_lower;
    std::vector<PatternRule> m_patterns;
    std::unordered_set<std::wstring> m_logged;
};

extern Translator g_translator;
void EnsureTranslatorInitialized();
