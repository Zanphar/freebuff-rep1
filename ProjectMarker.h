// ProjectMarker.h
// Core logic for Freebuff Project Folder Fix.
//
// Freebuff marks a folder as a project with a .freebuff folder that holds a
// project-id file. That marker causes the error:
//   "This folder already belongs to a project. Open that project instead."
// Renaming the marker folder frees the folder for a new project.

#pragma once

#ifndef _WIN32
#error ProjectMarker.h needs Windows.
#endif

#include <windows.h>
#include <objbase.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <string>
#include <system_error>

namespace pf {

namespace fs = std::filesystem;

inline constexpr wchar_t kMarkerDir[] = L".freebuff";
inline constexpr wchar_t kIdFile[] = L"project-id";
inline constexpr wchar_t kBackupPrefix[] = L".freebuff.bak-";

inline std::wstring Trim(std::wstring text) {
  const auto space = [](wchar_t c) {
    return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n';
  };
  size_t begin = 0;
  size_t end = text.size();
  while (begin < end && space(text[begin])) ++begin;
  while (end > begin && space(text[end - 1])) --end;
  return text.substr(begin, end - begin);
}

inline std::wstring Widen(const std::string& text) {
  if (text.empty()) return std::wstring();
  const int len = MultiByteToWideChar(CP_ACP, 0, text.data(),
                                      static_cast<int>(text.size()), nullptr, 0);
  if (len <= 0) return std::wstring();
  std::wstring wide(static_cast<size_t>(len), L'\0');
  MultiByteToWideChar(CP_ACP, 0, text.data(), static_cast<int>(text.size()),
                      &wide[0], len);
  return wide;
}

inline std::wstring Pad2(unsigned value) {
  return value < 10 ? L"0" + std::to_wstring(value) : std::to_wstring(value);
}

inline std::wstring NowStamp() {
  SYSTEMTIME now{};
  GetLocalTime(&now);
  return std::to_wstring(now.wYear) + Pad2(now.wMonth) + Pad2(now.wDay) +
         L"-" + Pad2(now.wHour) + Pad2(now.wMinute) + Pad2(now.wSecond);
}

// Reads .freebuff/project-id. Returns false when the file is missing or empty.
inline bool ReadProjectId(const fs::path& folder, std::wstring& id) {
  id.clear();
  const fs::path file = folder / kMarkerDir / kIdFile;
  HANDLE handle = CreateFileW(file.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE |
                                  FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                              nullptr);
  if (handle == INVALID_HANDLE_VALUE) return false;

  char buffer[512] = {};
  DWORD read = 0;
  const BOOL ok = ReadFile(handle, buffer, sizeof(buffer) - 1, &read, nullptr);
  CloseHandle(handle);
  if (!ok || read == 0) return false;

  const int len = MultiByteToWideChar(CP_UTF8, 0, buffer,
                                      static_cast<int>(read), nullptr, 0);
  if (len <= 0) return false;
  std::wstring text(static_cast<size_t>(len), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, buffer, static_cast<int>(read), &text[0], len);
  id = Trim(text);
  return !id.empty();
}

struct FolderState {
  bool markerDir = false;    // .freebuff is a folder
  bool markerOther = false;  // .freebuff exists but is not a folder
  bool hasId = false;
  std::wstring id;
  std::wstring backupName;  // newest .freebuff.bak-* name
  int backupCount = 0;

  bool Any() const { return markerDir || markerOther || backupCount > 0; }
};

inline FolderState Inspect(const fs::path& folder) {
  FolderState state;
  std::error_code ec;

  const fs::path marker = folder / kMarkerDir;
  if (fs::is_directory(marker, ec)) {
    state.markerDir = true;
    state.hasId = ReadProjectId(folder, state.id);
  } else if (fs::exists(marker, ec)) {
    state.markerOther = true;
  }

  try {
    fs::directory_iterator it(folder,
                              fs::directory_options::skip_permission_denied,
                              ec);
    if (!ec) {
      for (const auto& entry : it) {
        std::error_code itemEc;
        if (!entry.is_directory(itemEc) || itemEc) continue;
        const std::wstring name = entry.path().filename().wstring();
        if (name.rfind(kBackupPrefix, 0) == 0) {
          ++state.backupCount;
          if (name > state.backupName) state.backupName = name;
        }
      }
    }
  } catch (const fs::filesystem_error&) {
  }

  return state;
}

// Renames .freebuff to .freebuff.bak-<time>. Deletes nothing.
inline bool Detach(const fs::path& folder, fs::path& backup,
                   std::wstring& error) {
  backup.clear();
  error.clear();
  std::error_code ec;

  const fs::path marker = folder / kMarkerDir;
  if (!fs::is_directory(marker, ec)) {
    error = fs::exists(marker, ec)
                ? L"The marker is not a folder. Inspect it by hand."
                : L"This folder has no project marker.";
    return false;
  }

  const std::wstring stamp = NowStamp();
  fs::path target = folder / (std::wstring(kBackupPrefix) + stamp);
  for (int n = 2; fs::exists(target, ec); ++n) {
    target = folder / (std::wstring(kBackupPrefix) + stamp + L"-" +
                       std::to_wstring(n));
  }

  fs::rename(marker, target, ec);
  if (ec) {
    error = L"Could not rename the marker folder. " + Widen(ec.message());
    return false;
  }
  backup = target;
  return true;
}

// Renames the newest .freebuff.bak-* back to .freebuff.
inline bool RestoreLatest(const fs::path& folder, fs::path& restoredFrom,
                          std::wstring& error) {
  restoredFrom.clear();
  error.clear();
  std::error_code ec;

  const FolderState state = Inspect(folder);
  if (state.backupName.empty()) {
    error = L"No backup found in this folder.";
    return false;
  }
  if (state.markerDir || state.markerOther) {
    error = L"A marker is present. Detach it first, then restore the backup.";
    return false;
  }

  fs::rename(folder / state.backupName, folder / kMarkerDir, ec);
  if (ec) {
    error = L"Could not restore the backup. " + Widen(ec.message());
    return false;
  }
  restoredFrom = folder / state.backupName;
  return true;
}

// ---------------------------------------------------------------------------
// Repair of a broken or missing project marker
// ---------------------------------------------------------------------------

inline constexpr char kGitignore[] =
    "# Freebuff Desktop finds this folder's chats through project-id; do not "
    "edit or commit it\n"
    "/project-id\n"
    "/.gitignore\n";

inline std::wstring WinError(DWORD code) {
  LPWSTR buffer = nullptr;
  const DWORD len = FormatMessageW(
      FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
          FORMAT_MESSAGE_IGNORE_INSERTS,
      nullptr, code, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
  std::wstring text = (len && buffer) ? Trim(buffer) : std::wstring();
  if (buffer) LocalFree(buffer);
  if (text.empty()) text = L"Windows error " + std::to_wstring(code);
  return text;
}

// Freebuff 0.0.211 accepts a version 4 UUID with variant 8, 9, a or b.
// Its own pattern is:
//   ^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$
// Other shapes make Freebuff refuse to open the folder.
inline bool IsValidProjectId(const std::wstring& id) {
  if (id.size() != 36) return false;
  for (size_t i = 0; i < id.size(); ++i) {
    const wchar_t c = id[i];
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (c != L'-') return false;
    } else if (!iswxdigit(c)) {
      return false;
    }
  }
  if (id[14] != L'4') return false;
  const wchar_t variant = static_cast<wchar_t>(towlower(id[19]));
  return variant == L'8' || variant == L'9' || variant == L'a' ||
         variant == L'b';
}

inline std::string ToUtf8(const std::wstring& text) {
  const int len = WideCharToMultiByte(CP_UTF8, 0, text.data(),
                                      static_cast<int>(text.size()), nullptr,
                                      0, nullptr, nullptr);
  if (len <= 0) return std::string();
  std::string bytes(static_cast<size_t>(len), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                      &bytes[0], len, nullptr, nullptr);
  return bytes;
}

inline std::wstring NewUuid() {
  GUID guid{};
  if (FAILED(CoCreateGuid(&guid))) return std::wstring();
  wchar_t buffer[40] = {};
  if (!StringFromGUID2(guid, buffer, 40)) return std::wstring();
  std::wstring text(buffer + 1, 36);
  std::transform(text.begin(), text.end(), text.begin(), [](wchar_t c) {
    return static_cast<wchar_t>(towlower(c));
  });
  return text;
}

inline bool WriteFileBytes(const fs::path& path, const std::string& bytes,
                           std::wstring& error) {
  HANDLE handle =
      CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                  FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    error = L"Could not write " + path.filename().wstring() + L". " +
            WinError(GetLastError());
    return false;
  }
  DWORD written = 0;
  const BOOL ok = WriteFile(handle, bytes.data(),
                            static_cast<DWORD>(bytes.size()), &written,
                            nullptr);
  const DWORD last = ok ? 0 : GetLastError();
  CloseHandle(handle);
  if (!ok || written != bytes.size()) {
    error = L"Could not write " + path.filename().wstring() + L". " +
            WinError(last ? last : ERROR_WRITE_FAULT);
    return false;
  }
  return true;
}

inline bool CanWriteFolder(const fs::path& folder, std::wstring& error) {
  const fs::path probe =
      folder / (L".freebuff_write_test_" +
                std::to_wstring(GetCurrentProcessId()) + L"_" +
                std::to_wstring(GetTickCount()) + L".tmp");
  HANDLE handle = CreateFileW(
      probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
      FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    error = WinError(GetLastError());
    return false;
  }
  CloseHandle(handle);
  DeleteFileW(probe.c_str());
  return true;
}

inline bool ClearReadOnly(const fs::path& path, bool& changed,
                          std::wstring& error) {
  const DWORD attrs = GetFileAttributesW(path.c_str());
  if (attrs == INVALID_FILE_ATTRIBUTES) return true;
  if ((attrs & FILE_ATTRIBUTE_READONLY) == 0) return true;
  if (!SetFileAttributesW(path.c_str(), attrs & ~FILE_ATTRIBUTE_READONLY)) {
    error = L"Could not clear the read-only attribute of " + path.wstring() +
            L". " + WinError(GetLastError());
    return false;
  }
  changed = true;
  return true;
}

inline constexpr wchar_t kDbFile[] = L"desktop-v2.db";

enum class DatabaseStatus { None, Ok, Damaged, Unreadable };

// Reads the SQLite header of .freebuff/desktop-v2.db. An empty file is fine:
// SQLite fills it in on the first write.
inline DatabaseStatus InspectDatabase(const fs::path& folder,
                                      std::wstring& error) {
  error.clear();
  const fs::path db = folder / kMarkerDir / kDbFile;
  std::error_code ec;
  if (!fs::exists(db, ec)) return DatabaseStatus::None;

  HANDLE handle = CreateFileW(
      db.c_str(), GENERIC_READ,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    error = L"Could not read .freebuff/" + std::wstring(kDbFile) + L". " +
            WinError(GetLastError());
    return DatabaseStatus::Unreadable;
  }

  LARGE_INTEGER size{};
  GetFileSizeEx(handle, &size);
  char header[16] = {};
  DWORD read = 0;
  ReadFile(handle, header, sizeof(header), &read, nullptr);
  CloseHandle(handle);

  if (size.QuadPart == 0) return DatabaseStatus::Ok;
  if (read < sizeof(header) ||
      std::memcmp(header, "SQLite format 3\0", sizeof(header)) != 0 ||
      size.QuadPart < 512) {
    return DatabaseStatus::Damaged;
  }
  return DatabaseStatus::Ok;
}

inline bool MoveFileAside(const fs::path& file, const std::wstring& stamp,
                          std::wstring& backupName, std::wstring& error) {
  std::error_code ec;
  if (!fs::exists(file, ec)) return true;

  fs::path target = file;
  target += L".bak-" + stamp;
  for (int n = 2; fs::exists(target, ec); ++n) {
    target = file;
    target += L".bak-" + stamp + L"-" + std::to_wstring(n);
  }

  fs::rename(file, target, ec);
  if (ec) {
    error = L"Could not move " + file.filename().wstring() + L". " +
            Widen(ec.message());
    return false;
  }
  if (backupName.empty()) backupName = target.filename().wstring();
  return true;
}

// Moves a damaged database and its sidecar files aside. Freebuff then makes a
// new database on the next open. The old bytes stay in .freebuff for recovery.
inline bool MoveDamagedDatabase(const fs::path& folder,
                                std::wstring& backupName,
                                std::wstring& error) {
  backupName.clear();
  error.clear();
  const fs::path marker = folder / kMarkerDir;
  const std::wstring stamp = NowStamp();

  if (!MoveFileAside(marker / kDbFile, stamp, backupName, error)) return false;
  std::wstring ignored;
  MoveFileAside(marker / L"desktop-v2.db-wal", stamp, ignored, ignored);
  MoveFileAside(marker / L"desktop-v2.db-shm", stamp, ignored, ignored);
  return true;
}

inline bool IsRemoteFolder(const fs::path& folder) {
  const std::wstring path = folder.wstring();
  if (path.size() >= 2 && path[0] == L'\\' && path[1] == L'\\') return true;
  const std::wstring root = folder.root_name().wstring();
  if (root.empty()) return false;
  return GetDriveTypeW((root + L"\\").c_str()) == DRIVE_REMOTE;
}

inline bool MoveMarkerAside(const fs::path& folder, fs::path& backup,
                            std::wstring& error) {
  backup.clear();
  error.clear();
  std::error_code ec;

  const fs::path marker = folder / kMarkerDir;
  if (!fs::exists(marker, ec)) return true;

  const std::wstring stamp = NowStamp();
  fs::path target = folder / (std::wstring(kBackupPrefix) + stamp);
  for (int n = 2; fs::exists(target, ec); ++n) {
    target = folder / (std::wstring(kBackupPrefix) + stamp + L"-" +
                       std::to_wstring(n));
  }

  fs::rename(marker, target, ec);
  if (ec) {
    error = L"Could not move the marker aside. " + Widen(ec.message());
    return false;
  }
  backup = target;
  return true;
}

inline bool CreateMarkerFolder(const fs::path& folder, const std::wstring& id,
                               std::wstring& error) {
  const fs::path marker = folder / kMarkerDir;
  std::error_code ec;
  fs::create_directory(marker, ec);
  if (ec) {
    error = L"Could not create .freebuff. " + Widen(ec.message());
    return false;
  }

  if (!WriteFileBytes(marker / kIdFile, ToUtf8(id) + "\n", error))
    return false;
  if (!WriteFileBytes(marker / L".gitignore", kGitignore, error)) return false;

  std::wstring check;
  if (!ReadProjectId(folder, check) || check != id) {
    error = L"The new marker did not verify.";
    return false;
  }
  return true;
}

struct RepairReport {
  bool ok = false;
  bool healthy = false;
  bool replaced = false;
  bool gitignoreAdded = false;
  bool readonlyCleared = false;
  bool remoteDrive = false;
  bool databasePresent = false;
  bool databaseMoved = false;
  std::wstring databaseBackup;
  std::wstring databaseError;
  std::wstring id;
  std::wstring backupName;
  std::wstring error;
};

// Repairs the marker of a folder. A valid marker keeps its id. A missing or
// damaged marker is backed up and replaced with a new id.
inline RepairReport RepairLocalFolder(const fs::path& folder) {
  RepairReport report;
  std::wstring error;

  if (!CanWriteFolder(folder, error)) {
    report.error = L"The folder is not writable. " + error;
    return report;
  }
  report.remoteDrive = IsRemoteFolder(folder);

  const fs::path marker = folder / kMarkerDir;
  bool changed = false;
  if (!ClearReadOnly(marker, changed, error) ||
      !ClearReadOnly(marker / kIdFile, changed, error) ||
      !ClearReadOnly(marker / L".gitignore", changed, error)) {
    report.error = error;
    return report;
  }
  report.readonlyCleared = changed;

  const FolderState state = Inspect(folder);
  if (state.markerDir && state.hasId && IsValidProjectId(state.id)) {
    report.healthy = true;
    report.id = state.id;
    std::error_code ec;
    if (!fs::exists(marker / L".gitignore", ec)) {
      if (!WriteFileBytes(marker / L".gitignore", kGitignore, error)) {
        report.error = error;
        return report;
      }
      report.gitignoreAdded = true;
    }

    std::wstring dbError;
    const DatabaseStatus db = InspectDatabase(folder, dbError);
    report.databasePresent = db != DatabaseStatus::None;
    if (db == DatabaseStatus::Unreadable) {
      report.databaseError = dbError;
    } else if (db == DatabaseStatus::Damaged) {
      if (MoveDamagedDatabase(folder, report.databaseBackup, dbError)) {
        report.databaseMoved = true;
      } else {
        report.databaseError = dbError;
      }
    }

    report.ok = true;
    return report;
  }

  fs::path backup;
  if (!MoveMarkerAside(folder, backup, error)) {
    report.error = error;
    return report;
  }

  const std::wstring id = NewUuid();
  bool created = false;
  if (id.empty()) {
    error = L"Could not make a new project id.";
  } else {
    created = CreateMarkerFolder(folder, id, error);
  }

  if (created) {
    report.ok = true;
    report.replaced = true;
    report.id = id;
    report.backupName = backup.filename().wstring();
    return report;
  }

  std::error_code ec;
  fs::remove_all(marker, ec);
  if (!backup.empty()) fs::rename(backup, marker, ec);
  report.error = error;
  return report;
}

struct ResetReport {
  bool ok = false;
  std::wstring id;
  std::wstring backupName;
  std::wstring error;
};

// Backs up the whole .freebuff folder and writes a fresh marker with a new id.
inline ResetReport ResetLocalProject(const fs::path& folder) {
  ResetReport report;
  std::wstring error;

  if (!CanWriteFolder(folder, error)) {
    report.error = L"The folder is not writable. " + error;
    return report;
  }

  fs::path backup;
  if (!MoveMarkerAside(folder, backup, error)) {
    report.error = error;
    return report;
  }

  const std::wstring id = NewUuid();
  bool created = false;
  if (id.empty()) {
    error = L"Could not make a new project id.";
  } else {
    created = CreateMarkerFolder(folder, id, error);
  }

  if (created) {
    report.ok = true;
    report.id = id;
    report.backupName = backup.filename().wstring();
    return report;
  }

  std::error_code ec;
  fs::remove_all(folder / kMarkerDir, ec);
  if (!backup.empty()) fs::rename(backup, folder / kMarkerDir, ec);
  report.error = error;
  return report;
}

// ---------------------------------------------------------------------------
// Freebuff Desktop saved project list
// ---------------------------------------------------------------------------
//
// Freebuff keeps a map of local project paths in
//   %USERPROFILE%\.config\freebuff-desktop\state.json
// While that map has an entry for a folder, the "New project" route refuses
// the folder with "This folder already belongs to a project. Open that project
// instead." The hosted page hides that error behind "Couldn't open local
// folder. Please try again." Removing the entry (with a backup) lets Freebuff
// add the folder again. The folder and its .freebuff marker do not change.

inline bool IsFreebuffRunning() {
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snapshot == INVALID_HANDLE_VALUE) return false;

  PROCESSENTRY32W entry{};
  entry.dwSize = sizeof(entry);
  bool found = false;
  if (Process32FirstW(snapshot, &entry)) {
    do {
      std::wstring name = entry.szExeFile;
      std::transform(name.begin(), name.end(), name.begin(), [](wchar_t c) {
        return static_cast<wchar_t>(towlower(c));
      });
      if (name.find(L"freebuff") != std::wstring::npos) {
        found = true;
        break;
      }
    } while (Process32NextW(snapshot, &entry));
  }
  CloseHandle(snapshot);
  return found;
}

inline fs::path DesktopStatePath(std::wstring& error) {
  error.clear();
  wchar_t buffer[32768] = {};
  DWORD len = GetEnvironmentVariableW(L"FREEBUFF_DESKTOP_STATE_PATH", buffer,
                                      static_cast<DWORD>(std::size(buffer)));
  if (len > 0 && len < std::size(buffer)) return fs::path(buffer);

  len = GetEnvironmentVariableW(L"USERPROFILE", buffer,
                                static_cast<DWORD>(std::size(buffer)));
  if (len == 0 || len >= std::size(buffer)) {
    error = L"Could not find your user folder.";
    return fs::path();
  }
  return fs::path(buffer) / L".config" / L"freebuff-desktop" / L"state.json";
}

inline bool ReadFileBytes(const fs::path& path, std::string& bytes,
                          std::wstring& error) {
  bytes.clear();
  HANDLE handle = CreateFileW(
      path.c_str(), GENERIC_READ,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    error = L"Could not read " + path.filename().wstring() + L". " +
            WinError(GetLastError());
    return false;
  }

  LARGE_INTEGER size{};
  if (!GetFileSizeEx(handle, &size) || size.QuadPart < 0 ||
      size.QuadPart > 64 * 1024 * 1024) {
    CloseHandle(handle);
    error = path.filename().wstring() + L" has an unexpected size.";
    return false;
  }
  bytes.resize(static_cast<size_t>(size.QuadPart));

  size_t offset = 0;
  while (offset < bytes.size()) {
    DWORD read = 0;
    const DWORD want = static_cast<DWORD>(
        std::min<size_t>(bytes.size() - offset, 1u << 20));
    if (!ReadFile(handle, &bytes[offset], want, &read, nullptr)) {
      const DWORD last = GetLastError();
      CloseHandle(handle);
      error = L"Could not read " + path.filename().wstring() + L". " +
              WinError(last);
      return false;
    }
    offset += read;
    if (read == 0) break;
  }
  CloseHandle(handle);
  if (offset != bytes.size()) {
    error = path.filename().wstring() + L" ended early.";
    return false;
  }
  return true;
}

namespace jsonx {

inline void SkipWs(const std::string& text, size_t& index) {
  while (index < text.size()) {
    const char c = text[index];
    if (c != ' ' && c != '\t' && c != '\r' && c != '\n') break;
    ++index;
  }
}

inline int HexValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

inline bool ParseString(const std::string& text, size_t& index,
                        std::string& out) {
  if (index >= text.size() || text[index] != '"') return false;
  ++index;
  out.clear();
  while (index < text.size()) {
    const char c = text[index++];
    if (c == '"') return true;
    if (c != '\\') {
      out.push_back(c);
      continue;
    }
    if (index >= text.size()) return false;
    const char escape = text[index++];
    switch (escape) {
      case '"': out.push_back('"'); break;
      case '\\': out.push_back('\\'); break;
      case '/': out.push_back('/'); break;
      case 'b': out.push_back('\b'); break;
      case 'f': out.push_back('\f'); break;
      case 'n': out.push_back('\n'); break;
      case 'r': out.push_back('\r'); break;
      case 't': out.push_back('\t'); break;
      case 'u': {
        if (index + 4 > text.size()) return false;
        unsigned code = 0;
        for (int k = 0; k < 4; ++k) {
          const int value = HexValue(text[index++]);
          if (value < 0) return false;
          code = code * 16 + static_cast<unsigned>(value);
        }
        if (code < 0x80) {
          out.push_back(static_cast<char>(code));
        } else if (code < 0x800) {
          out.push_back(static_cast<char>(0xC0 | (code >> 6)));
          out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else {
          out.push_back(static_cast<char>(0xE0 | (code >> 12)));
          out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
          out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        }
        break;
      }
      default:
        return false;
    }
  }
  return false;
}

inline bool SkipString(const std::string& text, size_t& index) {
  std::string ignored;
  return ParseString(text, index, ignored);
}

inline bool SkipValue(const std::string& text, size_t& index) {
  SkipWs(text, index);
  if (index >= text.size()) return false;
  const char c = text[index];
  if (c == '"') return SkipString(text, index);
  if (c == '{' || c == '[') {
    const char open = c;
    const char close = c == '{' ? '}' : ']';
    int depth = 0;
    while (index < text.size()) {
      if (text[index] == '"') {
        if (!SkipString(text, index)) return false;
        continue;
      }
      if (text[index] == open) {
        ++depth;
      } else if (text[index] == close) {
        --depth;
        if (depth == 0) {
          ++index;
          return true;
        }
      }
      ++index;
    }
    return false;
  }

  const size_t start = index;
  while (index < text.size()) {
    const char d = text[index];
    if (d == ',' || d == '}' || d == ']' || d == ' ' || d == '\t' ||
        d == '\r' || d == '\n')
      break;
    ++index;
  }
  return index > start;
}

inline bool FindTopObject(const std::string& text, size_t& start,
                          size_t& end) {
  size_t index = 0;
  if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
      static_cast<unsigned char>(text[1]) == 0xBB &&
      static_cast<unsigned char>(text[2]) == 0xBF)
    index = 3;
  SkipWs(text, index);
  if (index >= text.size() || text[index] != '{') return false;
  start = index;
  if (!SkipValue(text, index)) return false;
  end = index;
  return true;
}

// Finds key in the object at objectStart and returns the value range.
inline bool FindMember(const std::string& text, size_t objectStart,
                       size_t objectEnd, const std::string& key,
                       size_t& valueStart, size_t& valueEnd) {
  if (objectStart >= text.size() || text[objectStart] != '{') return false;
  size_t index = objectStart + 1;
  while (true) {
    SkipWs(text, index);
    if (index >= objectEnd || text[index] == '}') return false;

    std::string memberKey;
    if (!ParseString(text, index, memberKey)) return false;
    SkipWs(text, index);
    if (index >= objectEnd || text[index] != ':') return false;
    ++index;
    SkipWs(text, index);
    const size_t start = index;
    if (!SkipValue(text, index)) return false;
    if (memberKey == key) {
      valueStart = start;
      valueEnd = index;
      return true;
    }
    SkipWs(text, index);
    if (index < objectEnd && text[index] == ',') {
      ++index;
      continue;
    }
    return false;
  }
}

// Removes one item (or object member) and its neighbour comma.
inline void EraseItem(std::string& text, size_t start, size_t end) {
  size_t after = end;
  while (after < text.size() && (text[after] == ' ' || text[after] == '\t' ||
                                 text[after] == '\r' || text[after] == '\n'))
    ++after;
  if (after < text.size() && text[after] == ',') {
    text.erase(start, after + 1 - start);
    return;
  }

  size_t before = start;
  while (before > 0 && (text[before - 1] == ' ' || text[before - 1] == '\t' ||
                        text[before - 1] == '\r' || text[before - 1] == '\n'))
    --before;
  if (before > 0 && text[before - 1] == ',') {
    text.erase(before - 1, end - (before - 1));
    return;
  }
  text.erase(start, end - start);
}

inline bool Balanced(const std::string& text) {
  int objects = 0;
  int arrays = 0;
  bool inString = false;
  for (size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (inString) {
      if (c == '\\') {
        ++i;
      } else if (c == '"') {
        inString = false;
      }
      continue;
    }
    if (c == '"') {
      inString = true;
    } else if (c == '{') {
      ++objects;
    } else if (c == '}') {
      if (--objects < 0) return false;
    } else if (c == '[') {
      ++arrays;
    } else if (c == ']') {
      if (--arrays < 0) return false;
    }
  }
  return !inString && objects == 0 && arrays == 0;
}

}  // namespace jsonx

inline std::wstring Utf8ToWide(const std::string& text) {
  if (text.empty()) return std::wstring();
  const int len = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                      static_cast<int>(text.size()), nullptr, 0);
  if (len <= 0) return std::wstring();
  std::wstring wide(static_cast<size_t>(len), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                      &wide[0], len);
  return wide;
}

inline std::wstring NormalizePathText(const std::wstring& path) {
  std::wstring out;
  out.reserve(path.size());
  for (wchar_t c : path) {
    if (c == L'/') c = L'\\';
    out.push_back(static_cast<wchar_t>(towlower(c)));
  }
  while (out.size() > 3 && out.back() == L'\\') out.pop_back();
  return out;
}

inline bool SamePathText(const std::wstring& left, const std::wstring& right) {
  return !left.empty() && NormalizePathText(left) == NormalizePathText(right);
}

inline bool RemoveObjectPathMember(std::string& state, const char* key,
                                   const std::wstring& target) {
  size_t objectStart = 0;
  size_t objectEnd = 0;
  if (!jsonx::FindTopObject(state, objectStart, objectEnd)) return false;

  size_t mapStart = 0;
  size_t mapEnd = 0;
  if (!jsonx::FindMember(state, objectStart, objectEnd, key, mapStart, mapEnd))
    return false;
  if (state[mapStart] != '{') return false;

  size_t index = mapStart + 1;
  while (true) {
    jsonx::SkipWs(state, index);
    if (index >= mapEnd || state[index] == '}') return false;

    const size_t keyStart = index;
    std::string decoded;
    if (!jsonx::ParseString(state, index, decoded)) return false;
    jsonx::SkipWs(state, index);
    if (index >= mapEnd || state[index] != ':') return false;
    ++index;
    jsonx::SkipWs(state, index);
    if (!jsonx::SkipValue(state, index)) return false;

    if (SamePathText(Utf8ToWide(decoded), target)) {
      jsonx::EraseItem(state, keyStart, index);
      return true;
    }

    jsonx::SkipWs(state, index);
    if (index < mapEnd && state[index] == ',') {
      ++index;
      continue;
    }
    return false;
  }
}

inline bool RemoveRecentPath(std::string& state, const std::wstring& target) {
  size_t objectStart = 0;
  size_t objectEnd = 0;
  if (!jsonx::FindTopObject(state, objectStart, objectEnd)) return false;

  size_t arrayStart = 0;
  size_t arrayEnd = 0;
  if (!jsonx::FindMember(state, objectStart, objectEnd, "recentProjects",
                         arrayStart, arrayEnd))
    return false;
  if (state[arrayStart] != '[') return false;

  size_t index = arrayStart + 1;
  while (true) {
    jsonx::SkipWs(state, index);
    if (index >= arrayEnd || state[index] == ']') return false;
    const size_t itemStart = index;
    if (state[index] == '"') {
      std::string decoded;
      if (!jsonx::ParseString(state, index, decoded)) return false;
      if (SamePathText(Utf8ToWide(decoded), target)) {
        jsonx::EraseItem(state, itemStart, index);
        return true;
      }
    } else {
      if (!jsonx::SkipValue(state, index)) return false;
    }

    jsonx::SkipWs(state, index);
    if (index < arrayEnd && state[index] == ',') {
      ++index;
      continue;
    }
    return false;
  }
}

inline bool RemoveGrantPath(std::string& state, const std::wstring& target) {
  size_t objectStart = 0;
  size_t objectEnd = 0;
  if (!jsonx::FindTopObject(state, objectStart, objectEnd)) return false;

  size_t arrayStart = 0;
  size_t arrayEnd = 0;
  if (!jsonx::FindMember(state, objectStart, objectEnd,
                         "deviceReconnectGrants", arrayStart, arrayEnd))
    return false;
  if (state[arrayStart] != '[') return false;

  size_t index = arrayStart + 1;
  while (true) {
    jsonx::SkipWs(state, index);
    if (index >= arrayEnd || state[index] == ']') return false;
    const size_t itemStart = index;
    if (!jsonx::SkipValue(state, index)) return false;
    const size_t itemEnd = index;

    if (state[itemStart] == '{') {
      size_t pathStart = 0;
      size_t pathEnd = 0;
      if (jsonx::FindMember(state, itemStart, itemEnd, "path", pathStart,
                            pathEnd) &&
          state[pathStart] == '"') {
        size_t cursor = pathStart;
        std::string decoded;
        if (jsonx::ParseString(state, cursor, decoded) &&
            SamePathText(Utf8ToWide(decoded), target)) {
          jsonx::EraseItem(state, itemStart, itemEnd);
          return true;
        }
      }
    }

    jsonx::SkipWs(state, index);
    if (index < arrayEnd && state[index] == ',') {
      ++index;
      continue;
    }
    return false;
  }
}

struct ForgetCounts {
  bool project = false;
  bool name = false;
  int recents = 0;
  int grants = 0;
  bool found = false;
};

// Removes every saved reference to folder from state.json text. Keeps all
// other bytes unchanged. A backup is the caller's job.
inline bool ForgetInStateJson(std::string& state, const std::wstring& folder,
                              ForgetCounts& counts, std::wstring& error) {
  counts = ForgetCounts();
  error.clear();

  size_t start = 0;
  size_t end = 0;
  if (!jsonx::FindTopObject(state, start, end)) {
    error = L"state.json is not a JSON object.";
    return false;
  }

  const std::wstring target = NormalizePathText(folder);
  while (RemoveObjectPathMember(state, "projects", target))
    counts.project = true;
  while (RemoveObjectPathMember(state, "projectNames", target))
    counts.name = true;
  while (RemoveRecentPath(state, target)) ++counts.recents;
  while (RemoveGrantPath(state, target)) ++counts.grants;

  counts.found = counts.project || counts.name || counts.recents > 0 ||
                 counts.grants > 0;

  if (!jsonx::Balanced(state)) {
    error = L"The changed state.json is not valid JSON. Nothing was saved.";
    return false;
  }
  return true;
}

struct ForgetReport {
  bool ok = false;
  bool found = false;
  bool removedProject = false;
  bool removedName = false;
  int removedRecents = 0;
  int removedGrants = 0;
  std::wstring statePath;
  std::wstring backupPath;
  std::wstring error;
};

// Removes the folder from Freebuff's saved project list. Freebuff must be
// closed. state.json is backed up first. The folder and .freebuff stay as is.
inline ForgetReport ForgetDesktopProject(const fs::path& folder,
                                        bool checkRunning = true) {
  ForgetReport report;
  std::wstring error;
  std::error_code ec;

  if (!fs::is_directory(folder, ec)) {
    report.error = L"The folder does not exist.";
    return report;
  }

  const fs::path statePath = DesktopStatePath(error);
  if (statePath.empty()) {
    report.error = error;
    return report;
  }
  report.statePath = statePath.wstring();
  if (!fs::exists(statePath, ec)) {
    report.ok = true;
    return report;
  }
  if (checkRunning && IsFreebuffRunning()) {
    report.error =
        L"Freebuff is running. Close it completely, then try again.";
    return report;
  }

  std::string original;
  if (!ReadFileBytes(statePath, original, error)) {
    report.error = error;
    return report;
  }

  std::string edited = original;
  ForgetCounts counts;
  if (!ForgetInStateJson(edited, folder.lexically_normal().wstring(), counts,
                         error)) {
    report.error = error;
    return report;
  }
  if (!counts.found) {
    report.ok = true;
    return report;
  }

  fs::path backup = statePath;
  backup += L".bak-" + NowStamp();
  for (int n = 2; fs::exists(backup, ec); ++n) {
    backup = statePath;
    backup += L".bak-" + NowStamp() + L"-" + std::to_wstring(n);
  }
  if (!CopyFileW(statePath.c_str(), backup.c_str(), FALSE)) {
    report.error = L"Could not back up state.json. " + WinError(GetLastError());
    return report;
  }
  report.backupPath = backup.wstring();

  fs::path temp = statePath;
  temp += L".pf-tmp";
  if (!WriteFileBytes(temp, edited, error)) {
    DeleteFileW(temp.c_str());
    report.error = error;
    return report;
  }
  if (!MoveFileExW(temp.c_str(), statePath.c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    const DWORD last = GetLastError();
    DeleteFileW(temp.c_str());
    report.error = L"Could not replace state.json. " + WinError(last);
    return report;
  }

  std::string verify;
  std::wstring verifyError;
  ForgetCounts left;
  if (!ReadFileBytes(statePath, verify, verifyError) ||
      !ForgetInStateJson(verify, folder.lexically_normal().wstring(), left,
                         verifyError) ||
      left.found) {
    CopyFileW(backup.c_str(), statePath.c_str(), FALSE);
    report.error = L"The new state.json did not verify. The backup was put back.";
    return report;
  }

  report.ok = true;
  report.found = true;
  report.removedProject = counts.project;
  report.removedName = counts.name;
  report.removedRecents = counts.recents;
  report.removedGrants = counts.grants;
  return report;
}

}  // namespace pf
