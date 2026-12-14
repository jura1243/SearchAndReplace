/*
	SearchAndReplace - плагин для far2l: поиск и замена текста в файлах.

	Вызов: F11 -> "Поиск и замена..."
	Обрабатываются выделенные файлы активной панели; если выделения нет -
	файл под курсором. Выделенные каталоги (или каталог под курсором)
	обходятся рекурсивно, если включена галочка "Подкаталоги" (по умолчанию).
	Файлы в UTF-8: обычный текст и regex (ECMAScript), игнорирование регистра
	для латиницы и кириллицы. Прочие кодировки: текст (включая кириллицу
	CP1251/CP866/KOI8-R) без regex.
	Опция "Резервная копия .bak" сохраняет исходный файл перед заменой.
	Кнопка "Просмотр" показывает число совпадений в каждом файле без записи.
*/

#define _FAR_NO_NAMELESS_UNIONS
#include "farplug-wide.h"
#include "WinCompat.h"

#include <utils.h>
#include <KeyFileHelper.h>

#include <algorithm>
#include <cstdlib>
#include <regex>
#include <string>
#include <vector>

#define INI_LOCATION InMyConfig("plugins/searchandreplace/config.ini")
#define INI_SECTION  "Settings"

#define SEARCHANDREPLACE_VERSION L"1.3"

static const DWORD64 MAX_FILE_SIZE = 64 * 1024 * 1024;

static PluginStartupInfo g_info;
static FarStandardFunctions g_fsf;
static std::wstring g_search, g_replace;
static bool g_icase = false, g_regex = false, g_backup = false;
static bool g_subdirs = true;

// порядок строк должен совпадать с порядком строк в configs/plug/*.lng
enum {
	MMenu,
	MTitle,
	MOk,
	MSearchLabel,
	MReplaceLabel,
	MIcase,
	MRegex,
	MBackup,
	MCount,
	MReplaceBtn,
	MPreviewBtn,
	MCancelBtn,
	MBadInput,
	MBadRegex,
	MNotFilePanel,
	MNoFile,
	MNoFileHint,
	MChanged,
	MReplacements,
	MNoMatch,
	MFailed,
	MPreviewTitle,
	MPreviewMatches,
	MPreviewNone,
	MPreviewError,
	MErrRead,
	MErrUtf8,
	MErrLarge,
	MErrWrite,
	MErrBackup,
	MSubdirs,
};

static const wchar_t *GetMsg(int id)
{
	return g_info.GetMsg(g_info.ModuleNumber, id);
}

static void ShowMessage(DWORD flags, const std::vector<std::wstring> &lines)
{
	std::vector<const wchar_t *> items;
	items.push_back(GetMsg(MTitle));
	for (const auto &line : lines)
		items.push_back(line.c_str());
	items.push_back(GetMsg(MOk));
	g_info.Message(g_info.ModuleNumber, flags, nullptr, items.data(), (int)items.size(), 1);
}

// Регистр складывается детерминированно, без зависимости от локали:
// латиница, вся кириллица (включая ё/Ё, украинские/белорусские/сербские),
// Latin-1. Штатный icase std::wregex кириллицу не складывает даже под
// C.UTF-8, поэтому свои traits.
static wchar_t FoldChar(wchar_t c)
{
	if (c >= L'A' && c <= L'Z')
		return c + (L'a' - L'A');
	if (c >= 0x0400 && c <= 0x040F) // Ѐ..Џ (Ё, Є, І, Ї, Ў, Ђ..)
		return c + 0x50;
	if (c >= 0x0410 && c <= 0x042F) // А-Я
		return c + 0x20;
	if (c >= 0x0460 && c <= 0x0481 && !(c & 1)) // исторические пары
		return c + 1;
	if (c >= 0x048A && c <= 0x04BF && !(c & 1)) // Ғ/ғ, Җ/җ, Ҡ/ҡ..
		return c + 1;
	if (c == 0x04C0) // Ӏ → ӏ
		return 0x04CF;
	if (c >= 0x04C1 && c <= 0x052F && !(c & 1)) // Ӂ..Ӿ, Ӱ..ԯ (включая Ԁ..ԯ)
		return c + 1;
	if (c >= 0x00C0 && c <= 0x00DE && c != 0x00D7) // À-Þ кроме ×
		return c + 0x20;
	return c;
}

struct SearchRegexTraits : std::regex_traits<wchar_t> {
	char_type translate_nocase(char_type c) const { return FoldChar(c); }
};

typedef std::basic_regex<wchar_t, SearchRegexTraits> SearchRegex;
typedef std::regex_iterator<std::wstring::const_iterator, wchar_t, SearchRegexTraits> SearchRegexIter;

static std::regex_constants::syntax_option_type RegexFlags(bool icase)
{
	std::regex_constants::syntax_option_type flags = std::regex_constants::ECMAScript;
	if (icase)
		flags |= std::regex_constants::icase;
	return flags;
}

static bool ValidateRegex(const std::wstring &pattern, bool icase)
{
	try {
		SearchRegex re(pattern, RegexFlags(icase));
		return true;
	} catch (const std::regex_error &) {
		return false;
	}
}

static std::wstring EscapeLiteral(const std::wstring &s)
{
	std::wstring out;
	for (wchar_t c : s) {
		if (wcschr(L"\\^$.|?*+()[]{}", c))
			out += L'\\';
		out += c;
	}
	return out;
}

static int CountMatches(const std::wstring &s, const SearchRegex &re)
{
	int n = 0;
	for (SearchRegexIter it(s.begin(), s.end(), re), end; it != end; ++it)
		++n;
	return n;
}

// Замена всех совпадений литералом: позиции берутся из regex-итератора,
// текст замены вставляется как есть (без интерпретации $1/$&).
static std::wstring SpliceLiteral(const std::wstring &s, const SearchRegex &re, const std::wstring &repl)
{
	std::wstring out;
	size_t pos = 0;
	for (SearchRegexIter it(s.begin(), s.end(), re), end; it != end; ++it) {
		const size_t mpos = (size_t)it->position();
		const size_t mlen = (size_t)it->length();
		out.append(s, pos, mpos - pos);
		out += repl;
		pos = mpos + mlen;
	}
	out.append(s, pos, std::wstring::npos);
	return out;
}

static bool DecodeBytes(const std::string &bytes, UINT cp, std::wstring &out)
{
	out.clear();
	if (bytes.empty())
		return true;
	const int len = (int)bytes.size();
	SetLastError(0);
	const int wlen = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, bytes.data(), len, nullptr, 0);
	if (wlen <= 0)
		return false;
	out.resize(wlen);
	const int got = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, bytes.data(), len, &out[0], wlen);
	if (got <= 0 || GetLastError() == ERROR_NO_UNICODE_TRANSLATION) {
		out.clear();
		return false;
	}
	out.resize(got);
	return true;
}

static std::string EncodeUtf8(const std::wstring &s)
{
	if (s.empty())
		return std::string();
	const int len = (int)s.size();
	const int blen = WideCharToMultiByte(CP_UTF8, 0, s.data(), len, nullptr, 0, nullptr, nullptr);
	std::string out(blen, '\0');
	WideCharToMultiByte(CP_UTF8, 0, s.data(), len, &out[0], blen, nullptr, nullptr);
	return out;
}

// Кодирование строки в однобайтовую кодировку; false, если какой-то символ
// в ней не представляется (проверка обратным декодированием).
static bool EncodeToCodepage(const std::wstring &s, UINT cp, std::string &out)
{
	out.clear();
	if (s.empty())
		return true;
	const int len = (int)s.size();
	const int blen = WideCharToMultiByte(cp, 0, s.data(), len, nullptr, 0, nullptr, nullptr);
	if (blen <= 0)
		return false;
	out.resize(blen);
	WideCharToMultiByte(cp, 0, s.data(), len, &out[0], blen, nullptr, nullptr);
	std::wstring back;
	if (!DecodeBytes(out, cp, back) || back != s) {
		out.clear();
		return false;
	}
	return true;
}

enum FileStatus { StOk, StRead, StUtf8, StLarge, StWrite, StBackup };

static FileStatus ReadWholeFile(const std::wstring &path, std::string &bytes)
{
	HANDLE h = CreateFile(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
	if (h == INVALID_HANDLE_VALUE)
		return StRead;
	LARGE_INTEGER size;
	if (!GetFileSizeEx(h, &size)) {
		CloseHandle(h);
		return StRead;
	}
	if ((DWORD64)size.QuadPart > MAX_FILE_SIZE) {
		CloseHandle(h);
		return StLarge;
	}
	bytes.resize((size_t)size.QuadPart);
	size_t off = 0;
	bool ok = true;
	while (off < bytes.size()) {
		const DWORD chunk = (DWORD)std::min<size_t>(bytes.size() - off, 1024 * 1024);
		DWORD got = 0;
		if (!ReadFile(h, &bytes[off], chunk, &got, nullptr)) {
			ok = false;
			break;
		}
		if (got == 0)
			break;
		off += got;
	}
	CloseHandle(h);
	if (!ok)
		return StRead;
	bytes.resize(off);
	return StOk;
}

// create_new=true: файл создаётся только если имя свободно (для .bak),
// иначе существующий файл перезаписывается с усечением до нового размера.
static bool WriteWholeFile(const std::wstring &path, const std::string &bytes, bool create_new)
{
	HANDLE h = CreateFile(path.c_str(), GENERIC_WRITE, 0, nullptr,
		create_new ? CREATE_NEW : OPEN_EXISTING, 0, nullptr);
	if (h == INVALID_HANDLE_VALUE)
		return false;
	bool ok = true;
	size_t off = 0;
	while (off < bytes.size()) {
		const DWORD chunk = (DWORD)std::min<size_t>(bytes.size() - off, 1024 * 1024);
		DWORD written = 0;
		if (!WriteFile(h, bytes.data() + off, chunk, &written, nullptr) || written == 0) {
			ok = false;
			break;
		}
		off += written;
	}
	if (ok && !create_new) {
		LARGE_INTEGER size;
		size.QuadPart = (LONGLONG)bytes.size();
		ok = SetFilePointerEx(h, size, nullptr, FILE_BEGIN) && SetEndOfFile(h);
	}
	CloseHandle(h);
	return ok;
}

// Фолдинг регистра в однобайтовых кириллических кодировках:
// CP1251 (А-Я C0-DF, Ё A8), CP866 (А-Я 80-9F, Ё F0),
// KOI8-R (А-Я E0-FF, Ё A3; регистр отличается битом 0x20 наоборот).
static unsigned char FoldByteCp(unsigned char c, UINT cp)
{
	if (c >= 'A' && c <= 'Z')
		return c + ('a' - 'A');
	switch (cp) {
		case 1251:
			if (c >= 0xC0 && c <= 0xDF)
				return c + 0x20;
			if (c == 0xA8)
				return 0xB8;
			break;
		case 866:
			if (c >= 0x80 && c <= 0x8F) // А-П → а-п
				return c + 0x20;
			if (c >= 0x90 && c <= 0x9F) // Р-Я → р-я (E0-EF, через псевдографику)
				return c + 0x50;
			if (c == 0xF0)
				return 0xF1;
			break;
		case 20866:
			if (c >= 0xE0 && c <= 0xFF)
				return c - 0x20;
			if (c == 0xA3)
				return 0xB3;
			break;
	}
	return c;
}

// Побайтовая замена для файлов не в UTF-8; поиск и замена кодируются
// в кодировку файла, регистр складывается по правилам этой кодировки.
static std::string ReplaceBytes(const std::string &data, const std::string &search,
	const std::string &repl, bool icase, UINT cp, int &matches)
{
	matches = 0;
	std::string haystack = data, needle = search;
	if (icase) {
		for (char &c : haystack)
			c = (char)FoldByteCp((unsigned char)c, cp);
		for (char &c : needle)
			c = (char)FoldByteCp((unsigned char)c, cp);
	}
	std::string out;
	size_t pos = 0;
	for (;;) {
		const size_t p = haystack.find(needle, pos);
		if (p == std::string::npos)
			break;
		out.append(data, pos, p - pos);
		out += repl;
		pos = p + search.size();
		++matches;
	}
	out.append(data, pos, std::string::npos);
	return out;
}

struct Options {
	bool icase, regex, backup, subdirs;
};

static FileStatus ProcessFile(const std::wstring &path, const std::wstring &search,
	const std::wstring &replace, const Options &opt, bool dry, int &matches, bool &changed)
{
	matches = 0;
	changed = false;

	std::string bytes;
	const FileStatus rst = ReadWholeFile(path, bytes);
	if (rst != StOk)
		return rst;

	std::wstring wide;
	std::string newbytes;
	if (DecodeBytes(bytes, CP_UTF8, wide)) {
		const std::wstring pattern = opt.regex ? search : EscapeLiteral(search);
		SearchRegex re(pattern, RegexFlags(opt.icase));
		matches = CountMatches(wide, re);
		if (matches == 0)
			return StOk;
		const std::wstring newwide = opt.regex
			? std::regex_replace(wide, re, replace)
			: SpliceLiteral(wide, re, replace);
		if (newwide == wide)
			return StOk;
		newbytes = EncodeUtf8(newwide);
	} else {
		if (opt.regex)
			return StUtf8;
		// кодировка файла неизвестна: пробуем кириллические однобайтовые
		// кодировки по убыванию распространённости, первая с совпадениями выигрывает
		static const UINT cps[] = {1251, 866, 20866};
		bool found = false;
		for (UINT cp : cps) {
			std::string needle, replbytes;
			if (!EncodeToCodepage(search, cp, needle) || !EncodeToCodepage(replace, cp, replbytes))
				continue;
			int m = 0;
			std::string nb = ReplaceBytes(bytes, needle, replbytes, opt.icase, cp, m);
			if (m > 0) {
				matches = m;
				newbytes = nb;
				found = true;
				break;
			}
		}
		if (!found || newbytes == bytes)
			return StOk;
	}

	changed = true;
	if (dry)
		return StOk;

	if (opt.backup && !WriteWholeFile(path + L".bak", bytes, true))
		return StBackup;
	if (!WriteWholeFile(path, newbytes, false))
		return StWrite;
	return StOk;
}

static std::wstring GetPanelDir()
{
	const int size = g_info.Control(PANEL_ACTIVE, FCTL_GETPANELDIR, 0, 0);
	if (size <= 0)
		return std::wstring();
	std::vector<wchar_t> buf(size);
	g_info.Control(PANEL_ACTIVE, FCTL_GETPANELDIR, size, (LONG_PTR)buf.data());
	return std::wstring(buf.data());
}

static bool GetItemData(bool selected, int index, std::wstring &name, bool &is_dir, bool &is_link)
{
	const int cmd = selected ? FCTL_GETSELECTEDPANELITEM : FCTL_GETCURRENTPANELITEM;
	const int size = g_info.Control(PANEL_ACTIVE, cmd, index, 0);
	if (size <= 0)
		return false;

	bool ok = false;
	PluginPanelItem *item = (PluginPanelItem *)malloc(size);
	if (item) {
		g_info.Control(PANEL_ACTIVE, cmd, index, (LONG_PTR)item);
		if (item->FindData.lpwszFileName) {
			name = item->FindData.lpwszFileName;
			is_dir = (item->FindData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
			is_link = (item->FindData.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
			ok = true;
		}
		free(item);
	}
	return ok;
}

// Рекурсивный обход каталога. Симлинки-каталоги не обходятся (защита от циклов),
// битые симлинки и устройства пропускаются; глубина ограничена на случай циклов
// через bind-монтирования.
static void CollectDirFiles(const std::wstring &dir, const std::wstring &rel,
	std::vector<std::wstring> &files, int depth = 0)
{
	if (depth >= 64)
		return;
	WIN32_FIND_DATAW fd;
	HANDLE h = FindFirstFile((dir + L"/*").c_str(), &fd);
	if (h == INVALID_HANDLE_VALUE)
		return;
	do {
		const std::wstring name = fd.cFileName;
		if (name == L"." || name == L"..")
			continue;
		if (fd.dwFileAttributes & (FILE_ATTRIBUTE_BROKEN | FILE_ATTRIBUTE_DEVICE_CHAR
				| FILE_ATTRIBUTE_DEVICE_BLOCK | FILE_ATTRIBUTE_DEVICE_FIFO))
			continue;
		const std::wstring childrel = rel.empty() ? name : rel + L"/" + name;
		if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
			if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
				CollectDirFiles(dir + L"/" + name, childrel, files, depth + 1);
		} else {
			files.push_back(childrel);
		}
	} while (FindNextFile(h, &fd));
	FindClose(h);
}

static std::vector<std::wstring> CollectFiles(bool subdirs)
{
	PanelInfo pi = {};
	g_info.Control(PANEL_ACTIVE, FCTL_GETPANELINFO, 0, (LONG_PTR)&pi);
	const bool selected = pi.SelectedItemsNumber > 0;
	const int count = selected ? pi.SelectedItemsNumber : 1;

	std::wstring prefix = GetPanelDir();
	if (!prefix.empty() && prefix.back() != L'/')
		prefix += L'/';

	std::vector<std::wstring> files;
	for (int i = 0; i < count; ++i) {
		std::wstring name;
		bool is_dir = false, is_link = false;
		if (!GetItemData(selected, i, name, is_dir, is_link))
			continue;
		if (name.empty() || name == L"." || name == L"..")
			continue;
		if (is_dir) {
			if (subdirs && !is_link)
				CollectDirFiles(prefix + name, name, files);
		} else {
			files.push_back(name);
		}
	}
	return files;
}

enum AskAction { AskCancel, AskReplace, AskPreview };

// индексы элементов диалога
enum {
	IDX_SEARCH = 2, IDX_REPLACE = 4,
	IDX_ICASE = 5, IDX_REGEX = 6, IDX_BACKUP = 7, IDX_SUBDIRS = 8, IDX_COUNT = 9,
	BTN_REPLACE = 11, BTN_PREVIEW = 12
};

// Переключение галочки "Подкаталоги" меняет число обрабатываемых файлов.
static LONG_PTR WINAPI DlgProc(HANDLE hDlg, int Msg, int Param1, LONG_PTR Param2)
{
	if (Msg == DN_BTNCLICK && Param1 == IDX_SUBDIRS) {
		const std::wstring t = std::wstring(GetMsg(MCount)) + L" "
			+ std::to_wstring(CollectFiles(Param2 != 0).size());
		g_info.SendDlgMessage(hDlg, DM_SETTEXTPTR, IDX_COUNT, (LONG_PTR)t.c_str());
	}
	return g_info.DefDlgProc(hDlg, Msg, Param1, Param2);
}

static AskAction AskOptions(int count, std::wstring &search, std::wstring &replace, Options &opt)
{
	const std::wstring count_text = std::wstring(GetMsg(MCount)) + L" " + std::to_wstring(count);
	const std::wstring title_text = std::wstring(GetMsg(MTitle)) + L" " + SEARCHANDREPLACE_VERSION;

	FarDialogItem items[] = {
		{DI_DOUBLEBOX, 3, 1, 62, 11, 0, {}, DIF_NONE,        0, title_text.c_str(), 0},
		{DI_TEXT,      5, 2,  0,  2, 0, {}, DIF_NONE,        0, GetMsg(MSearchLabel), 0},
		{DI_EDIT,      5, 3, 60,  3, 0, {}, DIF_HISTORY,     0, search.c_str(), 0},
		{DI_TEXT,      5, 4,  0,  4, 0, {}, DIF_NONE,        0, GetMsg(MReplaceLabel), 0},
		{DI_EDIT,      5, 5, 60,  5, 0, {}, DIF_HISTORY,     0, replace.c_str(), 0},
		{DI_CHECKBOX,  5, 6,  0,  6, 0, {}, DIF_NONE,        0, GetMsg(MIcase), 0},
		{DI_CHECKBOX, 30, 6,  0,  6, 0, {}, DIF_NONE,        0, GetMsg(MRegex), 0},
		{DI_CHECKBOX,  5, 7,  0,  7, 0, {}, DIF_NONE,        0, GetMsg(MBackup), 0},
		{DI_CHECKBOX, 30, 7,  0,  7, 0, {}, DIF_NONE,        0, GetMsg(MSubdirs), 0},
		{DI_TEXT,      5, 8,  0,  8, 0, {}, DIF_NONE,        0, count_text.c_str(), 0},
		{DI_TEXT,      5, 9,  0,  9, 0, {}, DIF_SEPARATOR,   0, L"", 0},
		{DI_BUTTON,    0, 10, 0, 10, 0, {}, DIF_CENTERGROUP, 1, GetMsg(MReplaceBtn), 0},
		{DI_BUTTON,    0, 10, 0, 10, 0, {}, DIF_CENTERGROUP, 0, GetMsg(MPreviewBtn), 0},
		{DI_BUTTON,    0, 10, 0, 10, 0, {}, DIF_CENTERGROUP, 0, GetMsg(MCancelBtn), 0},
	};
	items[IDX_SEARCH].Param.History = L"SearchAndReplaceSearch";
	items[IDX_REPLACE].Param.History = L"SearchAndReplaceReplace";
	items[IDX_ICASE].Param.Selected = opt.icase;
	items[IDX_REGEX].Param.Selected = opt.regex;
	items[IDX_BACKUP].Param.Selected = opt.backup;
	items[IDX_SUBDIRS].Param.Selected = opt.subdirs;

	HANDLE dlg = g_info.DialogInit(g_info.ModuleNumber, -1, -1, 66, 13, L"Contents",
		items, (int)(sizeof(items) / sizeof(items[0])), 0, 0, DlgProc, 0);
	if (dlg == INVALID_HANDLE_VALUE)
		return AskCancel;

	AskAction action = AskCancel;
	const int result = g_info.DialogRun(dlg);
	if (result == BTN_REPLACE || result == BTN_PREVIEW) {
		const wchar_t *s = (const wchar_t *)g_info.SendDlgMessage(dlg, DM_GETCONSTTEXTPTR, IDX_SEARCH, 0);
		const wchar_t *r = (const wchar_t *)g_info.SendDlgMessage(dlg, DM_GETCONSTTEXTPTR, IDX_REPLACE, 0);
		if (s && *s) {
			search = s;
			replace = r ? r : L"";
			opt.icase = g_info.SendDlgMessage(dlg, DM_GETCHECK, IDX_ICASE, 0) != 0;
			opt.regex = g_info.SendDlgMessage(dlg, DM_GETCHECK, IDX_REGEX, 0) != 0;
			opt.backup = g_info.SendDlgMessage(dlg, DM_GETCHECK, IDX_BACKUP, 0) != 0;
			opt.subdirs = g_info.SendDlgMessage(dlg, DM_GETCHECK, IDX_SUBDIRS, 0) != 0;
			action = (result == BTN_REPLACE) ? AskReplace : AskPreview;
		} else {
			ShowMessage(FMSG_WARNING, {GetMsg(MBadInput)});
		}
	}
	g_info.DialogFree(dlg);
	return action;
}

// Окно со списком "имя — число совпадений" для всех обрабатываемых файлов.
static void ShowPreview(const std::vector<std::wstring> &files, const std::wstring &search,
	const std::wstring &replace, const Options &opt)
{
	static const int status_msg[] = {0, MErrRead, MErrUtf8, MErrLarge, MErrWrite, MErrBackup};

	std::wstring prefix = GetPanelDir();
	if (!prefix.empty() && prefix.back() != L'/')
		prefix += L'/';

	std::vector<std::wstring> lines;
	for (const auto &name : files) {
		int matches = 0;
		bool changed = false;
		const FileStatus st = ProcessFile(prefix + name, search, replace, opt, true, matches, changed);
		std::wstring line = name + L" \x2014 ";
		if (st != StOk)
			line += std::wstring(GetMsg(MPreviewError)) + L": " + GetMsg(status_msg[st]);
		else if (matches == 0)
			line += GetMsg(MPreviewNone);
		else
			line += std::to_wstring(matches) + L" " + GetMsg(MPreviewMatches);
		lines.push_back(line);
	}

	std::vector<FarListItem> listitems(lines.size());
	size_t maxlen = 0;
	for (size_t i = 0; i < lines.size(); ++i) {
		listitems[i].Flags = 0;
		listitems[i].Text = lines[i].c_str();
		listitems[i].Reserved[0] = listitems[i].Reserved[1] = listitems[i].Reserved[2] = 0;
		if (lines[i].size() > maxlen)
			maxlen = lines[i].size();
	}
	FarList farlist = {(int)listitems.size(), listitems.data()};

	// DI_LISTBOX рисует свою рамку (2 строки), поэтому под контент нужно +2 строки
	const int content = std::max(1, std::min((int)lines.size(), 16));
	// +12: рамка списка и колонка маркера переполнения съедают несколько символов
	const int dlgwidth = (int)std::min<size_t>(std::max<size_t>(maxlen + 12, 44), 78);
	const int height = content + 7;
	FarDialogItem items[] = {
		{DI_DOUBLEBOX, 3, 1, dlgwidth - 2, height - 2, 0, {}, DIF_NONE, 0, GetMsg(MPreviewTitle), 0},
		{DI_LISTBOX,   5, 2, dlgwidth - 4, height - 4, 1, {}, DIF_NONE, 0, L"", 0},
		{DI_BUTTON,    0, height - 3, 0, height - 3, 0, {}, DIF_CENTERGROUP, 1, GetMsg(MOk), 0},
	};
	items[1].Param.ListItems = &farlist;

	HANDLE dlg = g_info.DialogInit(g_info.ModuleNumber, -1, -1, dlgwidth, height, L"Contents",
		items, (int)(sizeof(items) / sizeof(items[0])), 0, 0, nullptr, 0);
	if (dlg != INVALID_HANDLE_VALUE) {
		g_info.DialogRun(dlg);
		g_info.DialogFree(dlg);
	}
}

static void ReplaceFiles()
{
	PanelInfo pi = {};
	g_info.Control(PANEL_ACTIVE, FCTL_GETPANELINFO, 0, (LONG_PTR)&pi);
	if (pi.PanelType != PTYPE_FILEPANEL || pi.Plugin) {
		ShowMessage(FMSG_WARNING, {GetMsg(MNotFilePanel)});
		return;
	}

	std::wstring search = g_search, replace = g_replace;
	Options opt = {g_icase, g_regex, g_backup, g_subdirs};
	std::vector<std::wstring> files = CollectFiles(opt.subdirs);
	if (files.empty()) {
		ShowMessage(FMSG_WARNING, {GetMsg(MNoFile), GetMsg(MNoFileHint)});
		return;
	}
	for (;;) {
		const AskAction action = AskOptions((int)files.size(), search, replace, opt);
		if (action == AskCancel)
			return;
		if (opt.regex && !ValidateRegex(search, opt.icase)) {
			ShowMessage(FMSG_WARNING, {GetMsg(MBadRegex)});
			return;
		}
		// список пересчитывается после диалога: галочка "Подкаталоги"
		// могла измениться, и просмотр должен видеть актуальный список
		files = CollectFiles(opt.subdirs);
		if (action == AskPreview) {
			if (files.empty())
				ShowMessage(FMSG_WARNING, {GetMsg(MNoFile), GetMsg(MNoFileHint)});
			else
				ShowPreview(files, search, replace, opt);
			continue;
		}
		break; // AskReplace
	}

	if (files.empty()) {
		ShowMessage(FMSG_WARNING, {GetMsg(MNoFile), GetMsg(MNoFileHint)});
		return;
	}

	std::wstring prefix = GetPanelDir();
	if (!prefix.empty() && prefix.back() != L'/')
		prefix += L'/';

	int changed = 0, replacements = 0, nomatch = 0, failed = 0;
	for (const auto &name : files) {
		int matches = 0;
		bool was_changed = false;
		const FileStatus st = ProcessFile(prefix + name, search, replace, opt, false, matches, was_changed);
		if (st != StOk)
			++failed;
		else if (matches == 0)
			++nomatch;
		else {
			replacements += matches;
			if (was_changed)
				++changed;
		}
	}

	g_search = search;
	g_replace = replace;
	g_icase = opt.icase;
	g_regex = opt.regex;
	g_backup = opt.backup;
	g_subdirs = opt.subdirs;
	KeyFileHelper kfh(INI_LOCATION);
	kfh.SetString(INI_SECTION, "Search", search.c_str());
	kfh.SetString(INI_SECTION, "Replace", replace.c_str());
	kfh.SetInt(INI_SECTION, "IgnoreCase", opt.icase ? 1 : 0);
	kfh.SetInt(INI_SECTION, "Regex", opt.regex ? 1 : 0);
	kfh.SetInt(INI_SECTION, "Backup", opt.backup ? 1 : 0);
	kfh.SetInt(INI_SECTION, "Subdirs", opt.subdirs ? 1 : 0);

	g_info.Control(PANEL_ACTIVE, FCTL_UPDATEPANEL, 0, 0);
	g_info.Control(PANEL_ACTIVE, FCTL_REDRAWPANEL, 0, 0);

	std::vector<std::wstring> lines;
	lines.push_back(std::wstring(GetMsg(MChanged)) + L" " + std::to_wstring(changed));
	if (replacements)
		lines.push_back(std::wstring(GetMsg(MReplacements)) + L" " + std::to_wstring(replacements));
	if (nomatch)
		lines.push_back(std::wstring(GetMsg(MNoMatch)) + L" " + std::to_wstring(nomatch));
	if (failed)
		lines.push_back(std::wstring(GetMsg(MFailed)) + L" " + std::to_wstring(failed));
	ShowMessage(failed ? FMSG_WARNING : 0, lines);
}

SHAREDSYMBOL void WINAPI SetStartupInfoW(const struct PluginStartupInfo *Info)
{
	g_info = *Info;
	g_fsf = *Info->FSF;
	g_info.FSF = &g_fsf;

	KeyFileReadSection kfh(INI_LOCATION, INI_SECTION);
	wchar_t buf[1024];
	kfh.GetChars(buf, sizeof(buf) / sizeof(buf[0]), "Search", L"");
	g_search = buf;
	kfh.GetChars(buf, sizeof(buf) / sizeof(buf[0]), "Replace", L"");
	g_replace = buf;
	g_icase = kfh.GetInt("IgnoreCase", 0) != 0;
	g_regex = kfh.GetInt("Regex", 0) != 0;
	g_backup = kfh.GetInt("Backup", 0) != 0;
	g_subdirs = kfh.GetInt("Subdirs", 1) != 0;
}

SHAREDSYMBOL void WINAPI GetPluginInfoW(struct PluginInfo *Info)
{
	Info->StructSize = sizeof(*Info);
	Info->Flags = 0;
	static const wchar_t *menu_strings[1];
	menu_strings[0] = GetMsg(MMenu);
	Info->PluginMenuStrings = menu_strings;
	Info->PluginMenuStringsNumber = 1;
	Info->PluginConfigStrings = nullptr;
	Info->PluginConfigStringsNumber = 0;
}

SHAREDSYMBOL HANDLE WINAPI OpenPluginW(int OpenFrom, INT_PTR Item)
{
	if (OpenFrom == OPEN_PLUGINSMENU)
		ReplaceFiles();
	return INVALID_HANDLE_VALUE;
}

SHAREDSYMBOL int WINAPI GetMinFarVersionW()
{
	return FARMANAGERVERSION;
}
