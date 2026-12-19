/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file updater_main.cpp The updater program: installs a newer build of the game over the one that started it.
 *
 * The game starts a copy of this program from the temporary folder and closes. The program waits for that, downloads
 * the package of the build from the releases page, checks it against the checksum list of the release, unpacks it,
 * checks that it holds the version and build that were asked for, copies its files over those of the game and starts
 * the game again. Files of the game folder which are not in the package are left alone.
 *
 *   sjgrpp-updater.exe --install-dir <folder> --version <name> --tag <release tag> --package <file name>
 *                      [--wait-pid <process>] [--restart <program> [--restart-command-line <command line>]]
 *                      [--language <ISO code>] [--base-url <url>] [--quiet]
 *
 * --restart-command-line is the command line the game was started with, so that it starts again in the same way.
 * --language is the language of the game ("pl_PL"); without it the program uses the language of Windows.
 * --base-url replaces the address of the releases page (tests); --quiet shows no window and no messages (tests), the
 * exit code tells how it went: 0 updated, 1 failed without changing the game, 2 failed with some files replaced,
 * 3 cancelled, 4 bad arguments.
 */

#if !defined(NOMINMAX)
#	define NOMINMAX
#endif

#include "update_package.h"
#include "updater_text.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cwchar>
#include <string>
#include <thread>
#include <vector>

#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <commctrl.h>
#include <shellapi.h>

#if defined(_MSC_VER)
#	pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#endif

namespace {

const wchar_t * const DEFAULT_BASE_URL = L"https://github.com/shoter/SJGRPP/releases/download/";
const wchar_t * const RELEASES_PAGE = L"https://github.com/shoter/SJGRPP/releases";
const char * const CHECKSUMS_NAME = "SHA256SUMS";

constexpr UINT WM_UPDATER_STATUS = WM_APP + 1;   ///< New status text; lParam is a std::wstring to delete.
constexpr UINT WM_UPDATER_PROGRESS = WM_APP + 2; ///< New progress; wParam is 0..PROGRESS_RANGE.
constexpr UINT WM_UPDATER_DONE = WM_APP + 3;     ///< The work is done.
constexpr int PROGRESS_RANGE = 1000;

constexpr DWORD GAME_EXIT_TIMEOUT = 60 * 1000;   ///< How long to wait for the game to close, in milliseconds.
constexpr int COPY_ATTEMPTS = 20;                ///< How often to try replacing a file that is in use.
constexpr DWORD COPY_RETRY_DELAY = 250;          ///< Time between those attempts, in milliseconds.

/** Exit codes of the program. */
enum ExitCode : int {
	EXIT_UPDATED = 0,
	EXIT_FAILED_UNCHANGED = 1,
	EXIT_FAILED_PARTIAL = 2,
	EXIT_CANCELLED = 3,
	EXIT_BAD_ARGUMENTS = 4,
};

/** What the program was asked to do. */
struct Options {
	std::filesystem::path install_dir;        ///< Folder of the game.
	std::string version;                      ///< Version name the package has to have.
	std::string tag;                          ///< Tag of the release to install.
	std::string package;                      ///< File name of the package in the release.
	DWORD wait_pid = 0;                       ///< Process to wait for before touching the game folder, 0 for none.
	std::filesystem::path restart;            ///< Program to start afterwards, empty for none.
	std::wstring restart_command_line;        ///< Command line to start it with, empty for just the program.
	std::wstring base_url = DEFAULT_BASE_URL; ///< Where the files of releases are.
	bool quiet = false;                       ///< No window and no messages.
	UpdaterLanguage language = UpdaterLanguage::English; ///< Language of the window and the messages.
};

std::wstring ToWide(std::string_view text)
{
	if (text.empty()) return {};
	int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
	std::wstring result(length, L'\0');
	MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length);
	return result;
}

std::string ToUtf8(std::wstring_view text)
{
	if (text.empty()) return {};
	int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
	std::string result(length, '\0');
	WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length, nullptr, nullptr);
	return result;
}

std::string PathText(const std::filesystem::path &path)
{
	return ToUtf8(path.native());
}

/** Tells the window how the work is going, and the work whether the player closed the window. */
struct Reporter {
	HWND window = nullptr;                ///< Window to tell, nullptr for none.
	std::atomic<bool> cancelled{false};   ///< The player wants to stop.
	std::atomic<bool> can_cancel{true};   ///< Stopping is still possible: no file of the game was replaced yet.
	int last_progress = -1;

	UpdaterLanguage language = UpdaterLanguage::English; ///< Language of the texts.

	void Status(UpdaterText text)
	{
		if (this->window != nullptr) PostMessageW(this->window, WM_UPDATER_STATUS, 0, reinterpret_cast<LPARAM>(new std::wstring(ToWide(GetUpdaterText(text, this->language)))));
	}

	/** Progress of a part of the work, which takes the range [from, to] of the whole (0..PROGRESS_RANGE). */
	void Progress(int from, int to, uint64_t done, uint64_t total)
	{
		int progress = total == 0 ? from : from + static_cast<int>((to - from) * std::min(done, total) / total);
		if (progress == this->last_progress) return;
		this->last_progress = progress;
		if (this->window != nullptr) PostMessageW(this->window, WM_UPDATER_PROGRESS, static_cast<WPARAM>(progress), 0);
	}
};

/** Closes an internet handle when it goes out of scope. */
struct InternetHandle {
	HINTERNET handle;

	explicit InternetHandle(HINTERNET handle) : handle(handle) {}
	InternetHandle(const InternetHandle &) = delete;
	InternetHandle &operator=(const InternetHandle &) = delete;
	~InternetHandle() { if (this->handle != nullptr) WinHttpCloseHandle(this->handle); }
	operator HINTERNET() const { return this->handle; }
};

std::string LastErrorText(const char *what)
{
	return std::string(what) + " (error " + std::to_string(GetLastError()) + ")";
}

/**
 * Download a file.
 * @param url Address of the file.
 * @param sink Gets the data as it arrives, and the size of the whole file when the server tells it (0 otherwise);
 *             returns false to stop the download.
 * @param[out] error What went wrong, when something did.
 * @return Whether the whole file was downloaded.
 */
bool Download(const std::wstring &url, const std::function<bool(const char *data, size_t length, uint64_t total)> &sink, std::string &error)
{
	const std::string name = ToUtf8(url);

	URL_COMPONENTS parts{};
	wchar_t host[256] = {};
	wchar_t path[4096] = {};
	wchar_t extra[1024] = {};
	parts.dwStructSize = sizeof(parts);
	parts.lpszHostName = host;
	parts.dwHostNameLength = static_cast<DWORD>(std::size(host));
	parts.lpszUrlPath = path;
	parts.dwUrlPathLength = static_cast<DWORD>(std::size(path));
	parts.lpszExtraInfo = extra;
	parts.dwExtraInfoLength = static_cast<DWORD>(std::size(extra));
	if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts)) {
		error = "bad address " + name;
		return false;
	}

	InternetHandle session(WinHttpOpen(L"SJGRPP-Updater", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
	if (session == nullptr) {
		error = LastErrorText("cannot use the internet connection");
		return false;
	}
	/* Older versions of Windows do not offer TLS 1.2 by themselves, and do not know TLS 1.3. */
	DWORD protocols = 0x00000800 | 0x00002000; // WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
	if (!WinHttpSetOption(session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
		protocols = 0x00000800;
		WinHttpSetOption(session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
	}

	InternetHandle connection(WinHttpConnect(session, host, parts.nPort, 0));
	if (connection == nullptr) {
		error = LastErrorText("cannot connect to the server");
		return false;
	}

	const std::wstring request_path = std::wstring(path) + extra;
	InternetHandle request(WinHttpOpenRequest(connection, L"GET", request_path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
			parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0));
	if (request == nullptr
			|| !WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
			|| !WinHttpReceiveResponse(request, nullptr)) {
		error = LastErrorText(("cannot download " + name).c_str());
		return false;
	}

	DWORD status = 0;
	DWORD size = sizeof(status);
	WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
	if (status != 200) {
		error = "cannot download " + name + " (the server answered " + std::to_string(status) + ")";
		return false;
	}

	uint64_t total = 0;
	wchar_t length_text[32] = {};
	size = sizeof(length_text);
	if (WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, length_text, &size, WINHTTP_NO_HEADER_INDEX)) {
		total = std::wcstoull(length_text, nullptr, 10);
	}

	std::vector<char> buffer(64 * 1024);
	uint64_t received = 0;
	for (;;) {
		DWORD read = 0;
		if (!WinHttpReadData(request, buffer.data(), static_cast<DWORD>(buffer.size()), &read)) {
			error = LastErrorText(("the download of " + name + " broke off").c_str());
			return false;
		}
		if (read == 0) break;
		received += read;
		if (!sink(buffer.data(), read, total)) {
			if (error.empty()) error = "cancelled";
			return false;
		}
	}
	if (total != 0 && received != total) {
		error = "the download of " + name + " is incomplete";
		return false;
	}
	return true;
}

/**
 * Calculate the SHA-256 checksum of a file.
 * @param file The file.
 * @param[out] hex The checksum as lower case hexadecimal digits.
 * @return Whether the file could be read.
 */
bool Sha256OfFile(const std::filesystem::path &file, std::string &hex)
{
	BCRYPT_ALG_HANDLE algorithm = nullptr;
	BCRYPT_HASH_HANDLE hash = nullptr;
	HANDLE handle = INVALID_HANDLE_VALUE;
	bool ok = false;

	do {
		if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) break;
		if (BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) != 0) break;
		handle = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
		if (handle == INVALID_HANDLE_VALUE) break;

		std::vector<uint8_t> buffer(256 * 1024);
		bool failed = false;
		for (;;) {
			DWORD read = 0;
			if (!ReadFile(handle, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr)) {
				failed = true;
				break;
			}
			if (read == 0) break;
			if (BCryptHashData(hash, buffer.data(), read, 0) != 0) {
				failed = true;
				break;
			}
		}
		if (failed) break;

		uint8_t digest[32];
		if (BCryptFinishHash(hash, digest, sizeof(digest), 0) != 0) break;
		static const char digits[] = "0123456789abcdef";
		hex.clear();
		for (uint8_t byte : digest) {
			hex += digits[byte >> 4];
			hex += digits[byte & 0xF];
		}
		ok = true;
	} while (false);

	if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
	if (hash != nullptr) BCryptDestroyHash(hash);
	if (algorithm != nullptr) BCryptCloseAlgorithmProvider(algorithm, 0);
	return ok;
}

/** Path of this program. */
std::filesystem::path OwnPath()
{
	std::wstring path(MAX_PATH, L'\0');
	for (;;) {
		DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
		if (length < path.size()) {
			path.resize(length);
			return path;
		}
		path.resize(path.size() * 2);
	}
}

/**
 * Check that files can be written in a folder.
 */
bool IsFolderWritable(const std::filesystem::path &folder)
{
	const std::filesystem::path probe = folder / L"sjgrpp-updater-write-test.tmp";
	HANDLE handle = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
	if (handle == INVALID_HANDLE_VALUE) return false;
	CloseHandle(handle);
	return true;
}

/**
 * Copy the files of the unpacked package over those of the game.
 * @param root Game folder of the package.
 * @param install_dir Folder of the game.
 * @param reporter Gets the progress.
 * @param[out] error What went wrong, when something did.
 * @return Whether every file was copied.
 */
bool InstallFiles(const std::filesystem::path &root, const std::filesystem::path &install_dir, Reporter &reporter, std::string &error)
{
	std::error_code ec;
	std::vector<std::filesystem::path> files;
	for (auto it = std::filesystem::recursive_directory_iterator(root, ec); !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
		if (it->is_regular_file(ec)) files.push_back(it->path().lexically_relative(root));
	}
	if (ec) {
		error = "cannot read the unpacked files";
		return false;
	}

	const std::filesystem::path own_path = OwnPath();
	size_t done = 0;
	for (const std::filesystem::path &file : files) {
		const std::filesystem::path target = install_dir / file;
		reporter.Progress(850, PROGRESS_RANGE, done++, files.size());

		/* A program cannot replace itself; the game starts a copy, so that this is only so when run by hand. */
		if (std::filesystem::equivalent(target, own_path, ec)) continue;

		std::filesystem::create_directories(target.parent_path(), ec);
		bool copied = false;
		for (int attempt = 0; attempt < COPY_ATTEMPTS && !copied; attempt++) {
			if (attempt != 0) Sleep(COPY_RETRY_DELAY);
			/* Read-only files are not replaced as they are. */
			DWORD attributes = GetFileAttributesW(target.c_str());
			if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY) != 0) {
				SetFileAttributesW(target.c_str(), attributes & ~FILE_ATTRIBUTE_READONLY);
			}
			copied = CopyFileW((root / file).c_str(), target.c_str(), FALSE) != 0;
		}
		if (!copied) {
			error = LastErrorText(("cannot replace " + PathText(target)).c_str());
			return false;
		}
	}
	return true;
}

/**
 * Start a program.
 * @param program The program.
 * @param command_line Command line to start it with, empty for just the program.
 * @param folder Folder to start it in.
 */
void StartProgram(const std::filesystem::path &program, std::wstring command_line, const std::filesystem::path &folder)
{
	if (command_line.empty()) command_line = L"\"" + program.native() + L"\"";
	STARTUPINFOW startup_info{};
	startup_info.cb = sizeof(startup_info);
	PROCESS_INFORMATION process_info{};
	if (CreateProcessW(program.c_str(), command_line.data(), nullptr, nullptr, FALSE, 0, nullptr, folder.c_str(), &startup_info, &process_info)) {
		CloseHandle(process_info.hThread);
		CloseHandle(process_info.hProcess);
	}
}

/**
 * Do the update.
 * @param options What to install where.
 * @param reporter Gets the progress, and tells when the player wants to stop.
 * @param[out] error What went wrong, when something did.
 * @return How it went.
 */
ExitCode RunUpdate(const Options &options, Reporter &reporter, std::string &error)
{
	std::error_code ec;

	/* The game has to be gone before its files can be replaced. */
	if (options.wait_pid != 0) {
		reporter.Status(UpdaterText::StatusWaiting);
		HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, options.wait_pid);
		if (process != nullptr) {
			DWORD result = WaitForSingleObject(process, GAME_EXIT_TIMEOUT);
			CloseHandle(process);
			if (result != WAIT_OBJECT_0) {
				error = "the game did not close";
				return EXIT_FAILED_UNCHANGED;
			}
		}
	}

	if (!std::filesystem::is_directory(options.install_dir, ec) || !IsFolderWritable(options.install_dir)) {
		error = "cannot write to the folder of the game, " + PathText(options.install_dir);
		return EXIT_FAILED_UNCHANGED;
	}

	const std::filesystem::path work_dir = std::filesystem::temp_directory_path(ec) / L"sjgrpp-updater" / (L"work-" + std::to_wstring(GetCurrentProcessId()));
	std::filesystem::remove_all(work_dir, ec);
	std::filesystem::create_directories(work_dir, ec);
	if (ec) {
		error = "cannot create the folder " + PathText(work_dir);
		return EXIT_FAILED_UNCHANGED;
	}
	/* Whatever happens, the download does not stay behind. */
	struct Cleanup {
		const std::filesystem::path &folder;
		~Cleanup() { std::error_code ec; std::filesystem::remove_all(this->folder, ec); }
	} cleanup{work_dir};

	auto stopped = [&]() { return reporter.cancelled.load(); };
	const std::wstring release_url = options.base_url + ToWide(options.tag) + L"/";

	/* The checksums of the files of the release. */
	reporter.Status(UpdaterText::StatusDownloading);
	std::string checksums;
	bool got = Download(release_url + ToWide(CHECKSUMS_NAME), [&](const char *data, size_t length, uint64_t) {
		checksums.append(data, length);
		return !stopped() && checksums.size() < 1024 * 1024;
	}, error);
	if (stopped()) return EXIT_CANCELLED;
	if (!got) return EXIT_FAILED_UNCHANGED;

	auto expected_checksum = FindSha256Sum(checksums, options.package);
	if (!expected_checksum.has_value()) {
		error = "the release " + options.tag + " has no checksum for " + options.package;
		return EXIT_FAILED_UNCHANGED;
	}

	/* The package. */
	const std::filesystem::path package = work_dir / L"package.zip";
	{
		HANDLE file = CreateFileW(package.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE) {
			error = "cannot write " + PathText(package);
			return EXIT_FAILED_UNCHANGED;
		}
		uint64_t received = 0;
		bool write_failed = false;
		got = Download(release_url + ToWide(options.package), [&](const char *data, size_t length, uint64_t total) {
			DWORD written = 0;
			if (!WriteFile(file, data, static_cast<DWORD>(length), &written, nullptr) || written != length) {
				write_failed = true;
				return false;
			}
			received += length;
			reporter.Progress(0, 600, received, total);
			return !stopped();
		}, error);
		CloseHandle(file);
		if (stopped()) return EXIT_CANCELLED;
		if (write_failed) error = "cannot write " + PathText(package) + " (is the disk full?)";
		if (!got) return EXIT_FAILED_UNCHANGED;
	}

	reporter.Status(UpdaterText::StatusChecking);
	reporter.Progress(600, 650, 0, 1);
	std::string checksum;
	if (!Sha256OfFile(package, checksum)) {
		error = "cannot read " + PathText(package);
		return EXIT_FAILED_UNCHANGED;
	}
	if (checksum != *expected_checksum) {
		error = "the downloaded package is damaged (its checksum is not the one of the release)";
		return EXIT_FAILED_UNCHANGED;
	}

	reporter.Status(UpdaterText::StatusUnpacking);
	const std::filesystem::path unpacked = work_dir / L"unpacked";
	bool extracted = ExtractZipFile(package, unpacked, error, [&](uint64_t done, uint64_t total) {
		reporter.Progress(650, 850, done, total);
		return !stopped();
	});
	if (stopped()) return EXIT_CANCELLED;
	if (!extracted) return EXIT_FAILED_UNCHANGED;

	auto root = FindUpdatePackageRoot(unpacked);
	if (!root.has_value()) {
		error = "the downloaded package does not say which version it is";
		return EXIT_FAILED_UNCHANGED;
	}
	if (!CheckUpdatePackage(*root, UpdateBuildInfo{options.version, options.tag}, error)) return EXIT_FAILED_UNCHANGED;

	/* From here on the game folder changes, and stopping would leave it half updated. */
	reporter.can_cancel = false;
	if (stopped()) return EXIT_CANCELLED;

	reporter.Status(UpdaterText::StatusInstalling);
	if (!InstallFiles(*root, options.install_dir, reporter, error)) return EXIT_FAILED_PARTIAL;

	reporter.Progress(0, PROGRESS_RANGE, 1, 1);
	return EXIT_UPDATED;
}

/** The parts of the window. */
struct WindowParts {
	HWND status = nullptr;
	HWND progress = nullptr;
	Reporter *reporter = nullptr;
};

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	WindowParts *parts = reinterpret_cast<WindowParts *>(GetWindowLongPtrW(window, GWLP_USERDATA));
	switch (message) {
		case WM_UPDATER_STATUS: {
			std::wstring *text = reinterpret_cast<std::wstring *>(lparam);
			if (parts != nullptr) SetWindowTextW(parts->status, text->c_str());
			delete text;
			return 0;
		}

		case WM_UPDATER_PROGRESS:
			if (parts != nullptr) SendMessageW(parts->progress, PBM_SETPOS, wparam, 0);
			return 0;

		case WM_UPDATER_DONE:
			DestroyWindow(window);
			return 0;

		case WM_CLOSE:
			if (parts != nullptr && parts->reporter->can_cancel) {
				parts->reporter->cancelled = true;
				SetWindowTextW(parts->status, ToWide(GetUpdaterText(UpdaterText::StatusStopping, parts->reporter->language)).c_str());
			}
			return 0;

		case WM_DESTROY:
			PostQuitMessage(0);
			return 0;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

/**
 * Create the window that shows the progress.
 */
HWND CreateProgressWindow(HINSTANCE instance, WindowParts &parts)
{
	const std::wstring title = ToWide(GetUpdaterText(UpdaterText::WindowTitle, parts.reporter->language));

	INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_PROGRESS_CLASS};
	InitCommonControlsEx(&controls);

	WNDCLASSEXW window_class{};
	window_class.cbSize = sizeof(window_class);
	window_class.lpfnWndProc = WindowProc;
	window_class.hInstance = instance;
	window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
	window_class.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
	window_class.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
	window_class.lpszClassName = L"SjgrppUpdater";
	RegisterClassExW(&window_class);

	HDC screen = GetDC(nullptr);
	const int dpi = GetDeviceCaps(screen, LOGPIXELSY);
	ReleaseDC(nullptr, screen);
	auto scale = [dpi](int value) { return MulDiv(value, dpi, 96); };

	RECT rect{0, 0, scale(420), scale(86)};
	const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
	AdjustWindowRect(&rect, style, FALSE);
	const int width = rect.right - rect.left;
	const int height = rect.bottom - rect.top;
	HWND window = CreateWindowExW(0, window_class.lpszClassName, title.c_str(), style,
			(GetSystemMetrics(SM_CXSCREEN) - width) / 2, (GetSystemMetrics(SM_CYSCREEN) - height) / 2, width, height,
			nullptr, nullptr, instance, nullptr);
	if (window == nullptr) return nullptr;

	parts.status = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
			scale(16), scale(16), scale(388), scale(20), window, nullptr, instance, nullptr);
	parts.progress = CreateWindowExW(0, PROGRESS_CLASSW, nullptr, WS_CHILD | WS_VISIBLE,
			scale(16), scale(46), scale(388), scale(22), window, nullptr, instance, nullptr);
	SendMessageW(parts.progress, PBM_SETRANGE32, 0, PROGRESS_RANGE);

	NONCLIENTMETRICSW metrics{};
	metrics.cbSize = sizeof(metrics);
	if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0)) {
		/* The font lives as long as the program does. */
		HFONT font = CreateFontIndirectW(&metrics.lfMessageFont);
		SendMessageW(parts.status, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
	}

	SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&parts));
	ShowWindow(window, SW_SHOWNORMAL);
	/* The game that started this program is closing, and Windows does not let a program without the focus take it:
	 * put the window in front of the others so that it does not open behind them. */
	SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
	SetWindowPos(window, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
	SetForegroundWindow(window);
	return window;
}

/**
 * Read the arguments of the program.
 * @return Whether they say what to install where.
 */
bool ParseArguments(Options &options)
{
	/* Until the game says which language it uses: the one of Windows. */
	if (PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_POLISH) options.language = UpdaterLanguage::Polish;

	int count = 0;
	LPWSTR *arguments = CommandLineToArgvW(GetCommandLineW(), &count);
	if (arguments == nullptr) return false;

	bool ok = true;
	for (int i = 1; i < count && ok; i++) {
		const std::wstring name = arguments[i];
		if (name == L"--quiet") {
			options.quiet = true;
			continue;
		}
		if (i + 1 >= count) {
			ok = false;
			break;
		}
		const std::wstring value = arguments[++i];
		if (name == L"--install-dir") {
			options.install_dir = value;
		} else if (name == L"--version") {
			options.version = ToUtf8(value);
		} else if (name == L"--tag") {
			options.tag = ToUtf8(value);
		} else if (name == L"--package") {
			options.package = ToUtf8(value);
		} else if (name == L"--wait-pid") {
			options.wait_pid = std::wcstoul(value.c_str(), nullptr, 10);
		} else if (name == L"--restart") {
			options.restart = value;
		} else if (name == L"--restart-command-line") {
			options.restart_command_line = value;
		} else if (name == L"--language") {
			options.language = UpdaterLanguageFromCode(ToUtf8(value));
		} else if (name == L"--base-url") {
			options.base_url = value;
			if (!options.base_url.ends_with(L'/')) options.base_url += L'/';
		} else {
			ok = false;
		}
	}
	LocalFree(arguments);

	/* The tag and the file name become part of an address, and nothing else. */
	auto is_name = [](const std::string &text) {
		return !text.empty() && text.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_") == std::string::npos && text.find("..") == std::string::npos;
	};
	return ok && !options.install_dir.empty() && !options.version.empty() && is_name(options.tag) && is_name(options.package);
}

} /* namespace */

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int)
{
	Options options;
	const bool arguments_ok = ParseArguments(options);
	auto text = [&options](UpdaterText id) { return ToWide(GetUpdaterText(id, options.language)); };
	const std::wstring title = text(UpdaterText::WindowTitle);
	if (!arguments_ok) {
		if (!options.quiet) MessageBoxW(nullptr, text(UpdaterText::NotStartedByGame).c_str(), title.c_str(), MB_OK | MB_ICONINFORMATION);
		return EXIT_BAD_ARGUMENTS;
	}

	Reporter reporter;
	reporter.language = options.language;
	WindowParts parts;
	parts.reporter = &reporter;
	if (!options.quiet) reporter.window = CreateProgressWindow(instance, parts);

	ExitCode result = EXIT_FAILED_UNCHANGED;
	std::string error;
	std::thread worker([&]() {
		try {
			result = RunUpdate(options, reporter, error);
		} catch (const std::exception &e) {
			/* Which files were replaced is not known here; before the installing started none were. */
			result = reporter.can_cancel ? EXIT_FAILED_UNCHANGED : EXIT_FAILED_PARTIAL;
			error = e.what();
		}
		if (reporter.window != nullptr) PostMessageW(reporter.window, WM_UPDATER_DONE, 0, 0);
	});

	if (reporter.window != nullptr) {
		MSG message;
		while (GetMessageW(&message, nullptr, 0, 0) > 0) {
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
	}
	worker.join();

	if (!error.empty() && result != EXIT_UPDATED && result != EXIT_CANCELLED) {
		const std::wstring reason = ToWide(TranslateUpdaterError(error, options.language));
		if (options.quiet) {
			/* For tests and logs, which do not depend on the language. */
			fprintf(stderr, "%s\n", error.c_str());
		} else if (result == EXIT_FAILED_PARTIAL) {
			const std::wstring message = text(UpdaterText::PartialIntro) + L"\n\n" + reason + L"\n\n" + text(UpdaterText::PartialDownload) + L"\n" + RELEASES_PAGE;
			MessageBoxW(nullptr, message.c_str(), title.c_str(), MB_OK | MB_ICONERROR);
		} else {
			const std::wstring message = text(UpdaterText::FailedIntro) + L"\n\n" + reason + L"\n\n" + text(UpdaterText::FailedUnchanged);
			MessageBoxW(nullptr, message.c_str(), title.c_str(), MB_OK | MB_ICONERROR);
		}
	}

	/* Back to the game, updated or as it was; not to one that is half replaced. */
	if (result != EXIT_FAILED_PARTIAL && !options.restart.empty()) StartProgram(options.restart, options.restart_command_line, options.install_dir);
	return result;
}
