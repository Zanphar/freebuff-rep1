// ProjectFolderFix.cpp
// Freebuff Project Folder Fix.
//
// A small Win32 GUI that frees a folder from a Freebuff project marker so the
// folder can open as a new project. It renames .freebuff to a backup folder and
// deletes no files.

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#define WIN32_LEAN_AND_MEAN

#include <windows.h>

#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <windowsx.h>

#include <cwchar>
#include <filesystem>
#include <string>
#include <vector>

#include "ProjectMarker.h"

namespace {

namespace fs = std::filesystem;

constexpr wchar_t kWindowClass[] = L"FreebuffProjectFixWindow";
constexpr wchar_t kAppTitle[] = L"Freebuff Project Folder Fix";
constexpr size_t kMaxFolders = 5000;

enum : int {
  IDC_PATH = 1001,
  IDC_BROWSE,
  IDC_SCAN,
  IDC_RECURSE,
  IDC_LIST,
  IDC_DETACH,
  IDC_RESTORE,
  IDC_REPAIR,
  IDC_OPEN,
  IDC_LOG,
  IDC_STATUS,
  IDM_EXIT = 2001,
  IDM_ABOUT,
  IDM_SCAN,
  IDM_DETACH,
  IDM_RESTORE,
  IDM_REPAIR,
  IDM_RESET,
  IDM_FORGET,
  IDM_RESTART,
};

HWND g_main = nullptr;
HWND g_labelFolder = nullptr;
HWND g_labelLog = nullptr;
HWND g_path = nullptr;
HWND g_browse = nullptr;
HWND g_scan = nullptr;
HWND g_recurse = nullptr;
HWND g_list = nullptr;
HWND g_detach = nullptr;
HWND g_restore = nullptr;
HWND g_repair = nullptr;
HWND g_open = nullptr;
HWND g_log = nullptr;
HWND g_status = nullptr;
HFONT g_font = nullptr;
HBRUSH g_face = nullptr;
UINT g_dpi = 96;
std::wstring g_initialPath;

struct FreebuffProcesses {
  std::vector<DWORD> pids;
  std::wstring exePath;
};

FreebuffProcesses FindFreebuffProcesses();
std::wstring InstalledFreebuffPath();
bool StopFreebuff(const std::vector<DWORD>& pids, std::wstring& error);
bool FreebuffMainWindowOpen();
void AppendRestartLog(const std::wstring& message);
bool StartFreebuff(const std::wstring& exePath, std::wstring& error);

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

int D(int value) { return MulDiv(value, static_cast<int>(g_dpi), 96); }

UINT QueryDpi(HWND window) {
  using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
  const HMODULE user32 = GetModuleHandleW(L"user32.dll");
  auto fn = reinterpret_cast<GetDpiForWindowFn>(
      reinterpret_cast<void*>(GetProcAddress(user32, "GetDpiForWindow")));
  const UINT dpi = (fn && window) ? fn(window) : 96;
  return dpi ? dpi : 96;
}

std::wstring Two(unsigned value) {
  return value < 10 ? L"0" + std::to_wstring(value) : std::to_wstring(value);
}

std::wstring ReadPath() {
  if (!g_path) return std::wstring();
  const int len = GetWindowTextLengthW(g_path);
  std::wstring text(static_cast<size_t>(len) + 1, L'\0');
  GetWindowTextW(g_path, &text[0], len + 1);
  text.resize(static_cast<size_t>(len));
  return pf::Trim(text);
}

void SetStatus(const std::wstring& text) {
  if (g_status)
    SendMessageW(g_status, SB_SETTEXTW, 0,
                 reinterpret_cast<LPARAM>(text.c_str()));
}

void AppendLog(const std::wstring& message) {
  if (!g_log) return;
  SYSTEMTIME now{};
  GetLocalTime(&now);
  const std::wstring stamp =
      Two(now.wHour) + L":" + Two(now.wMinute) + L":" + Two(now.wSecond);
  const std::wstring line = L"[" + stamp + L"] " + message + L"\r\n";
  const int length = GetWindowTextLengthW(g_log);
  SendMessageW(g_log, EM_SETSEL, static_cast<WPARAM>(length),
               static_cast<LPARAM>(length));
  SendMessageW(g_log, EM_REPLACESEL, FALSE,
               reinterpret_cast<LPARAM>(line.c_str()));
  SendMessageW(g_log, EM_SCROLLCARET, 0, 0);
}

// ---------------------------------------------------------------------------
// Scan list
// ---------------------------------------------------------------------------

void ClearRows() {
  if (!g_list) return;
  const int count = ListView_GetItemCount(g_list);
  for (int i = 0; i < count; ++i) {
    LVITEMW item{};
    item.mask = LVIF_PARAM;
    item.iItem = i;
    if (ListView_GetItem(g_list, &item))
      delete reinterpret_cast<std::wstring*>(item.lParam);
  }
  ListView_DeleteAllItems(g_list);
}

std::wstring ShortState(const pf::FolderState& state) {
  if (state.markerDir)
    return state.hasId ? L"Marked" : L"Marked (no project-id)";
  if (state.markerOther) return L"Marker is not a folder";
  if (state.backupCount > 0) return L"Detached";
  return L"No marker";
}

std::wstring DetailText(const pf::FolderState& state) {
  if (state.hasId) return state.id;
  if (state.backupCount > 0) return state.backupName;
  return std::wstring();
}

void AddRow(const std::wstring& folder, const pf::FolderState& state) {
  auto* holder = new std::wstring(folder);
  LVITEMW item{};
  item.mask = LVIF_TEXT | LVIF_PARAM;
  item.iItem = ListView_GetItemCount(g_list);
  item.pszText = const_cast<wchar_t*>(holder->c_str());
  item.lParam = reinterpret_cast<LPARAM>(holder);
  const int index = ListView_InsertItem(g_list, &item);
  if (index < 0) {
    delete holder;
    return;
  }
  const std::wstring shortState = ShortState(state);
  ListView_SetItemText(g_list, index, 1,
                       const_cast<wchar_t*>(shortState.c_str()));
  const std::wstring detail = DetailText(state);
  if (!detail.empty())
    ListView_SetItemText(g_list, index, 2,
                         const_cast<wchar_t*>(detail.c_str()));
}

std::wstring SelectedFolder() {
  if (!g_list) return std::wstring();
  const int index = ListView_GetNextItem(g_list, -1, LVNI_SELECTED);
  if (index < 0) return std::wstring();
  LVITEMW item{};
  item.mask = LVIF_PARAM;
  item.iItem = index;
  if (!ListView_GetItem(g_list, &item)) return std::wstring();
  auto* holder = reinterpret_cast<std::wstring*>(item.lParam);
  return holder ? *holder : std::wstring();
}

void OnSelectionChanged() {
  if (!g_detach) return;
  const std::wstring folder = SelectedFolder();
  if (folder.empty()) {
    SetStatus(L"Select a folder in the list.");
    EnableWindow(g_detach, FALSE);
    EnableWindow(g_restore, FALSE);
    EnableWindow(g_open, FALSE);
    return;
  }

  const pf::FolderState state = pf::Inspect(folder);
  std::wstring text;
  if (state.markerDir) {
    text = L"Marked by Freebuff";
    text += state.hasId ? L" (project-id " + state.id + L")"
                        : L" (project-id is missing)";
  } else if (state.markerOther) {
    text = L".freebuff is not a folder. Inspect it by hand.";
  } else if (state.backupCount > 0) {
    text = L"Detached. Newest backup: " + state.backupName;
  } else {
    text = L"No marker. This folder can open as a new project.";
  }
  SetStatus(text);

  EnableWindow(g_detach, state.markerDir);
  EnableWindow(g_restore,
               state.backupCount > 0 && !state.markerDir && !state.markerOther);
  EnableWindow(g_repair, TRUE);
  EnableWindow(g_open, TRUE);
}

// ---------------------------------------------------------------------------
// Actions
// ---------------------------------------------------------------------------

void StartScan();

void OpenSelected() {
  const std::wstring folder = SelectedFolder();
  if (folder.empty()) return;
  ShellExecuteW(g_main, L"open", folder.c_str(), nullptr, nullptr,
                SW_SHOWNORMAL);
}

void Browse() {
  std::wstring picked;
  IFileOpenDialog* dialog = nullptr;
  const HRESULT hr =
      CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                       IID_IFileOpenDialog,
                       reinterpret_cast<void**>(&dialog));
  if (SUCCEEDED(hr) && dialog) {
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM |
                       FOS_PATHMUSTEXIST);
    dialog->SetTitle(L"Select the folder to fix");
    if (SUCCEEDED(dialog->Show(g_main))) {
      IShellItem* item = nullptr;
      if (SUCCEEDED(dialog->GetResult(&item)) && item) {
        PWSTR path = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
          picked = path;
          CoTaskMemFree(path);
        }
        item->Release();
      }
    }
    dialog->Release();
  }

  if (picked.empty()) {
    BROWSEINFOW info{};
    info.hwndOwner = g_main;
    info.lpszTitle = L"Select the folder to fix";
    info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE id = SHBrowseForFolderW(&info);
    if (id) {
      wchar_t buffer[MAX_PATH * 4] = {};
      const BOOL ok = SHGetPathFromIDListW(id, buffer);
      CoTaskMemFree(id);
      if (ok) picked = buffer;
    }
  }

  if (picked.empty()) return;
  SetWindowTextW(g_path, picked.c_str());
  StartScan();
}

void DetachSelected() {
  const std::wstring folder = SelectedFolder();
  if (folder.empty()) {
    MessageBoxW(g_main, L"Select a folder in the list first.", kAppTitle,
                MB_ICONINFORMATION | MB_OK);
    return;
  }

  const pf::FolderState state = pf::Inspect(folder);
  if (!state.markerDir) {
    MessageBoxW(g_main,
                L"This folder has no project marker. Nothing to detach.",
                kAppTitle, MB_ICONINFORMATION | MB_OK);
    return;
  }

  const std::wstring question =
      L"Detach this folder from its Freebuff project?\n\n" + folder +
      L"\n\nThe program renames .freebuff to .freebuff.bak-<time>.\n"
      L"It deletes no files. Restore Backup puts the marker back.";
  if (MessageBoxW(g_main, question.c_str(), L"Back Up and Detach",
                  MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES)
    return;

  fs::path backup;
  std::wstring error;
  if (!pf::Detach(folder, backup, error)) {
    AppendLog(L"Detach failed: " + error);
    MessageBoxW(g_main, error.c_str(), L"Detach failed",
                MB_ICONERROR | MB_OK);
    return;
  }

  AppendLog(L"Detached " + folder + L".");
  AppendLog(L"The marker is now " + backup.filename().wstring() + L".");
  StartScan();
}

void RestoreSelected() {
  const std::wstring folder = SelectedFolder();
  if (folder.empty()) {
    MessageBoxW(g_main, L"Select a folder in the list first.", kAppTitle,
                MB_ICONINFORMATION | MB_OK);
    return;
  }

  const pf::FolderState state = pf::Inspect(folder);
  if (state.markerDir || state.markerOther) {
    MessageBoxW(g_main,
                L"A marker is present in this folder.\n\n"
                L"Detach it first, then restore the backup.",
                kAppTitle, MB_ICONINFORMATION | MB_OK);
    return;
  }
  if (state.backupCount == 0) {
    MessageBoxW(g_main, L"No backup found in this folder.", kAppTitle,
                MB_ICONINFORMATION | MB_OK);
    return;
  }

  const std::wstring question =
      L"Restore " + state.backupName +
      L" as the marker of this folder?\n\n" + folder +
      L"\n\nFreebuff will then treat the folder as the old project again.";
  if (MessageBoxW(g_main, question.c_str(), L"Restore Backup",
                  MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES)
    return;

  fs::path restored;
  std::wstring error;
  if (!pf::RestoreLatest(folder, restored, error)) {
    AppendLog(L"Restore failed: " + error);
    MessageBoxW(g_main, error.c_str(), L"Restore failed",
                MB_ICONERROR | MB_OK);
    return;
  }

  AppendLog(L"Restored the marker of " + folder + L".");
  StartScan();
}

void RepairSelected() {
  const std::wstring folder = SelectedFolder();
  if (folder.empty()) {
    MessageBoxW(g_main, L"Select a folder in the list first.", kAppTitle,
                MB_ICONINFORMATION | MB_OK);
    return;
  }

  const pf::FolderState before = pf::Inspect(folder);
  const bool replace =
      !(before.markerDir && before.hasId && pf::IsValidProjectId(before.id));
  std::wstring dbError;
  const pf::DatabaseStatus database = pf::InspectDatabase(folder, dbError);
  const bool moveDatabase = database == pf::DatabaseStatus::Damaged;
  bool closeFreebuff = moveDatabase && FreebuffMainWindowOpen();

  if (replace || moveDatabase) {
    std::wstring question =
        L"Repair the local project data of this folder?\n\n" + folder + L"\n";
    if (replace)
      question +=
          L"\nThe marker is missing or damaged. The program backs it up and "
          L"writes a new one with a new project-id. Local chats of the old id "
          L"stay in the backup.";
    if (moveDatabase)
      question +=
          L"\nThe project database (.freebuff/desktop-v2.db) is damaged. The "
          L"program moves it aside. Freebuff makes a new one. Tabs and history "
          L"stay in the moved file.";
    if (closeFreebuff)
      question +=
          L"\n\nFreebuff is running. The program closes it now, moves the "
          L"database, and starts it again. Save your work first.";
    question += L"\n\nThe program deletes no files.";
    if (MessageBoxW(g_main, question.c_str(), L"Repair Folder",
                    MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES)
      return;
  }

  if (closeFreebuff && !FreebuffMainWindowOpen()) closeFreebuff = false;

  FreebuffProcesses processes;
  std::wstring freebuffExe;
  if (closeFreebuff) {
    processes = FindFreebuffProcesses();
    freebuffExe = InstalledFreebuffPath();
    if (freebuffExe.empty()) freebuffExe = processes.exePath;

    std::wstring stopError;
    if (!StopFreebuff(processes.pids, stopError)) {
      AppendLog(L"Repair stopped: " + stopError);
      MessageBoxW(g_main, stopError.c_str(), L"Close Freebuff first",
                  MB_ICONERROR | MB_OK);
      return;
    }
    AppendLog(L"Closed Freebuff.");
  }

  const pf::RepairReport report = pf::RepairLocalFolder(folder);

  std::wstring restartWarning;
  if (closeFreebuff) {
    if (freebuffExe.empty()) {
      restartWarning = L"Freebuff was closed. Start it by hand.";
    } else {
      std::wstring startError;
      if (StartFreebuff(freebuffExe, startError)) {
        AppendLog(L"Started Freebuff again.");
      } else {
        restartWarning = L"Freebuff was closed but did not start: " + startError;
        AppendLog(L"Restart warning: " + startError);
      }
    }
  }
  if (!report.ok) {
    AppendLog(L"Repair failed: " + report.error);
    std::wstring text = report.error;
    if (!restartWarning.empty()) text += L"\n\n" + restartWarning;
    MessageBoxW(g_main, text.c_str(), L"Repair failed",
                MB_ICONERROR | MB_OK);
    StartScan();
    return;
  }

  std::wstring summary;
  if (report.replaced) {
    AppendLog(L"Repaired " + folder + L". New project-id " + report.id +
              L".");
    if (!report.backupName.empty())
      AppendLog(L"Old marker saved as " + report.backupName + L".");
    summary = L"The folder was repaired.\n\nNew project-id:\n" + report.id;
    if (!report.backupName.empty())
      summary += L"\n\nOld marker saved as:\n" + report.backupName;
  } else {
    AppendLog(L"The marker of " + folder + L" is valid (" + report.id +
              L").");
    summary =
        L"The local project marker is valid.\n\nproject-id:\n" + report.id +
        L"\n\nIf Freebuff still shows the error, close Freebuff and use\n"
        L"File > Forget Saved Freebuff Entry.";
  }
  if (report.gitignoreAdded) {
    AppendLog(L"Restored .freebuff/.gitignore.");
    summary += L"\n\nThe .gitignore file was restored.";
  }
  if (report.readonlyCleared) {
    AppendLog(L"Cleared read-only attributes.");
    summary += L"\n\nRead-only attributes were cleared.";
  }
  if (report.databaseMoved) {
    AppendLog(L"Moved the damaged project database to " +
              report.databaseBackup + L".");
    summary += L"\n\nThe damaged database was moved to:\n" +
               report.databaseBackup +
               L"\nFreebuff will make a new one. Tabs and history stay in "
               L"the moved file.";
  }
  if (!report.databaseError.empty()) {
    AppendLog(L"Database warning: " + report.databaseError);
    summary += L"\n\nDatabase warning:\n" + report.databaseError;
  }
  if (report.remoteDrive) {
    AppendLog(L"The folder is on a network drive.");
    summary += L"\n\nThe folder is on a network drive. Freebuff cannot keep its "
               L"database there. Use a copy on the local disk.";
  }
  if (closeFreebuff) {
    if (restartWarning.empty())
      summary += L"\n\nFreebuff was started again. Open the folder in Freebuff.";
    else
      summary += L"\n\n" + restartWarning;
  } else {
    summary += L"\n\nStart Freebuff and open the folder again.";
  }
  MessageBoxW(g_main, summary.c_str(), L"Repair Folder",
              MB_ICONINFORMATION | MB_OK);
  StartScan();
}

void ResetSelected() {
  const std::wstring folder = SelectedFolder();
  if (folder.empty()) {
    MessageBoxW(g_main, L"Select a folder in the list first.", kAppTitle,
                MB_ICONINFORMATION | MB_OK);
    return;
  }

  const std::wstring question =
      L"Reset the local project data of this folder?\n\n" + folder +
      L"\n\nThe program backs up the whole .freebuff folder to "
      L".freebuff.bak-<time>, then writes a new marker with a new "
      L"project-id.\n\nLocal chats of the old project stay in the backup. "
      L"Freebuff sees a new local project.\n\nClose Freebuff before you "
      L"continue.";
  if (MessageBoxW(g_main, question.c_str(), L"Reset Local Project Data",
                  MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES)
    return;

  const pf::ResetReport report = pf::ResetLocalProject(folder);
  if (!report.ok) {
    AppendLog(L"Reset failed: " + report.error);
    const std::wstring text =
        report.error + L"\n\nClose Freebuff and try again.";
    MessageBoxW(g_main, text.c_str(), L"Reset failed",
                MB_ICONERROR | MB_OK);
    StartScan();
    return;
  }

  AppendLog(L"Reset the local project data of " + folder + L".");
  AppendLog(L"New project-id " + report.id + L".");
  if (!report.backupName.empty())
    AppendLog(L"Old folder saved as " + report.backupName + L".");

  const std::wstring oldData = report.backupName.empty()
                                   ? L"(no old marker)"
                                   : report.backupName;
  const std::wstring summary =
      L"The local project data was reset.\n\nNew project-id:\n" + report.id +
      L"\n\nOld data saved as:\n" + oldData +
      L"\n\nStart Freebuff and open the folder again.";
  MessageBoxW(g_main, summary.c_str(), L"Reset Local Project Data",
              MB_ICONINFORMATION | MB_OK);
  StartScan();
}

void ForgetSelected() {
  const std::wstring folder = SelectedFolder();
  if (folder.empty()) {
    MessageBoxW(g_main, L"Select a folder in the list first.", kAppTitle,
                MB_ICONINFORMATION | MB_OK);
    return;
  }

  const std::wstring question =
      L"Remove this folder from Freebuff's saved project list?\n\n" + folder +
      L"\n\nClose Freebuff first. The program backs up state.json and removes "
      L"only this folder's entry. The folder and .freebuff do not change.\n\n"
      L"Freebuff can then add the folder again.";
  if (MessageBoxW(g_main, question.c_str(), L"Forget Saved Freebuff Entry",
                  MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES)
    return;

  const pf::ForgetReport report = pf::ForgetDesktopProject(folder);
  if (!report.ok) {
    AppendLog(L"Forget failed: " + report.error);
    MessageBoxW(g_main, report.error.c_str(), L"Forget failed",
                MB_ICONERROR | MB_OK);
    return;
  }
  if (!report.found) {
    AppendLog(L"Freebuff has no saved project entry for " + folder + L".");
    const std::wstring text =
        L"Freebuff has no saved project entry for this folder.\n\n" + folder;
    MessageBoxW(g_main, text.c_str(), L"Forget Saved Freebuff Entry",
                MB_ICONINFORMATION | MB_OK);
    return;
  }

  AppendLog(L"Removed the saved Freebuff project entry for " + folder + L".");
  if (report.removedProject) AppendLog(L"Removed the project entry.");
  if (report.removedName) AppendLog(L"Removed the saved project name.");
  if (report.removedRecents > 0)
    AppendLog(L"Removed " + std::to_wstring(report.removedRecents) +
              L" recent-folder entry.");
  if (report.removedGrants > 0)
    AppendLog(L"Removed " + std::to_wstring(report.removedGrants) +
              L" device approval entry.");

  std::wstring summary =
      L"The saved entry was removed.\n\nBackup of state.json:\n" +
      report.backupPath +
      L"\n\nStart Freebuff and add the folder again.\n"
      L"The folder and its .freebuff marker did not change.";
  MessageBoxW(g_main, summary.c_str(), L"Forget Saved Freebuff Entry",
              MB_ICONINFORMATION | MB_OK);
  StartScan();
}

FreebuffProcesses FindFreebuffProcesses() {
  FreebuffProcesses result;
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snapshot == INVALID_HANDLE_VALUE) return result;

  PROCESSENTRY32W entry{};
  entry.dwSize = sizeof(entry);
  if (Process32FirstW(snapshot, &entry)) {
    do {
      std::wstring name = entry.szExeFile;
      std::transform(name.begin(), name.end(), name.begin(), [](wchar_t c) {
        return static_cast<wchar_t>(towlower(c));
      });
      if (name != L"freebuff.exe") continue;

      result.pids.push_back(entry.th32ProcessID);
      if (!result.exePath.empty()) continue;

      HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                                   entry.th32ProcessID);
      if (!process) continue;
      wchar_t path[32768] = {};
      DWORD size = static_cast<DWORD>(std::size(path));
      if (QueryFullProcessImageNameW(process, 0, path, &size))
        result.exePath = path;
      CloseHandle(process);
    } while (Process32NextW(snapshot, &entry));
  }
  CloseHandle(snapshot);
  return result;
}

std::wstring InstalledFreebuffPath() {
  wchar_t local[32768] = {};
  const DWORD len = GetEnvironmentVariableW(
      L"LOCALAPPDATA", local, static_cast<DWORD>(std::size(local)));
  if (len == 0 || len >= std::size(local)) return std::wstring();

  const fs::path path = fs::path(local) / L"Programs" /
                        L"@codebufffreebuff-desktop" / L"Freebuff.exe";
  std::error_code ec;
  if (!fs::exists(path, ec)) return std::wstring();
  return path.wstring();
}

struct MainWindowData {
  const std::vector<DWORD>* pids = nullptr;
  HWND best = nullptr;
  DWORD bestPid = 0;
  int bestScore = -1;
};

// Scores one window by its frame, not by its title. A main app window has a
// frame, it can be resized and maximized, and it has a minimize box. A preview,
// a pop-up and a dialog window fail one of these tests. A negative score drops
// the window.
int MainWindowScore(HWND window) {
  const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
  const LONG_PTR exStyle = GetWindowLongPtrW(window, GWL_EXSTYLE);

  if (exStyle & WS_EX_TOOLWINDOW) return -1;  // no taskbar button
  if (exStyle & WS_EX_NOACTIVATE) return -1;  // a floating pop-up
  if (style & WS_DISABLED) return -1;
  if (!(style & WS_CAPTION)) return -1;

  wchar_t className[256] = {};
  GetClassNameW(window, className, static_cast<int>(std::size(className)));
  if (lstrcmpiW(className, L"#32770") == 0) return -1;  // a dialog box

  int score = 0;
  if (style & WS_THICKFRAME) score += 4;   // the window can be resized
  if (style & WS_MAXIMIZEBOX) score += 4;  // the window can be maximized
  if (style & WS_MINIMIZEBOX) score += 2;
  return score;
}

BOOL CALLBACK FindFreebuffMainWindowProc(HWND window, LPARAM param) {
  auto* data = reinterpret_cast<MainWindowData*>(param);
  DWORD pid = 0;
  GetWindowThreadProcessId(window, &pid);
  if (std::find(data->pids->begin(), data->pids->end(), pid) ==
      data->pids->end())
    return TRUE;
  if (!IsWindowVisible(window)) return TRUE;
  if (GetWindow(window, GW_OWNER) != nullptr) return TRUE;  // owned by another

  const int score = MainWindowScore(window);
  if (score < 0) return TRUE;

  // Freebuff opens the main window first. A window that it opens later, like a
  // preview, sits above the main window. EnumWindows lists the top window
  // first, so the lowest window with the best frame wins. The size is not used.
  if (score >= data->bestScore) {
    data->best = window;
    data->bestPid = pid;
    data->bestScore = score;
  }
  return TRUE;
}

// Picks one window by its frame and not by its title: the normal app window
// first, then the one that Freebuff opened first. Preview and dialog windows
// are not closed.
bool FindFreebuffMainWindow(const std::vector<DWORD>& pids, HWND& window,
                            DWORD& pid) {
  window = nullptr;
  pid = 0;
  if (pids.empty()) return false;

  MainWindowData data{&pids};
  EnumWindows(FindFreebuffMainWindowProc, reinterpret_cast<LPARAM>(&data));
  if (!data.best) return false;
  window = data.best;
  pid = data.bestPid;
  return true;
}

bool HasFreebuffWindow(const std::vector<DWORD>& pids) {
  HWND window = nullptr;
  DWORD pid = 0;
  return FindFreebuffMainWindow(pids, window, pid);
}

// True when Freebuff runs and shows its main window. Repair and Restart use
// this one check. A command-line Freebuff process has no window, so it cannot
// stop Repair with "no main window".
bool FreebuffMainWindowOpen() {
  return HasFreebuffWindow(FindFreebuffProcesses().pids);
}

bool StopFreebuff(const std::vector<DWORD>& pids, std::wstring& error) {
  HWND window = nullptr;
  DWORD pid = 0;
  if (!FindFreebuffMainWindow(pids, window, pid)) {
    error =
        L"Freebuff has no main window. Close it from the taskbar, then try again.";
    return false;
  }

  HANDLE handle = OpenProcess(SYNCHRONIZE, FALSE, pid);
  if (!handle) {
    if (GetLastError() == ERROR_INVALID_PARAMETER) return true;
    error =
        L"Could not watch the Freebuff process. Close it from the taskbar, then try again.";
    return false;
  }

  wchar_t closeTitle[512] = {};
  GetWindowTextW(window, closeTitle, static_cast<int>(std::size(closeTitle)));
  AppendRestartLog(L"Close window \"" + std::wstring(closeTitle) +
                   L"\" pid " + std::to_wstring(pid) + L".");

  PostMessageW(window, WM_CLOSE, 0, 0);

  bool exited = false;
  for (int tick = 0; tick < 75; ++tick) {
    if (WaitForSingleObject(handle, 0) == WAIT_OBJECT_0) {
      exited = true;
      break;
    }
    MsgWaitForMultipleObjects(0, nullptr, FALSE, 200, QS_ALLINPUT);
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
  }

  CloseHandle(handle);
  if (!exited) {
    AppendRestartLog(L"The Freebuff process did not exit.");
    error = L"Freebuff did not close. Close it from the taskbar, then try again.";
    return false;
  }
  AppendRestartLog(L"The Freebuff process exited.");
  return true;
}

// Restart closes Freebuff, and Freebuff runs this program. The log pane goes
// away with it, so each Restart step also goes to a small text file.
void AppendRestartLog(const std::wstring& message) {
  wchar_t temp[MAX_PATH] = {};
  if (GetTempPathW(static_cast<DWORD>(std::size(temp)), temp) == 0) return;
  const std::wstring path =
      std::wstring(temp) + L"ProjectFolderFix-restart.log";

  SYSTEMTIME now{};
  GetLocalTime(&now);
  wchar_t stamp[64] = {};
  std::swprintf(stamp, std::size(stamp), L"%04u-%02u-%02u %02u:%02u:%02u ",
                now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute,
                now.wSecond);
  std::wstring text = std::wstring(stamp) + message + L"\r\n";

  const int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(),
                                       static_cast<int>(text.size()), nullptr, 0,
                                       nullptr, nullptr);
  if (size <= 0) return;
  std::string utf8(static_cast<size_t>(size), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                      utf8.data(), size, nullptr, nullptr);

  HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return;
  DWORD written = 0;
  WriteFile(file, utf8.data(), static_cast<DWORD>(utf8.size()), &written,
            nullptr);
  CloseHandle(file);
}

bool StartFreebuff(const std::wstring& exePath, std::wstring& error) {
  const HINSTANCE result = ShellExecuteW(nullptr, L"open", exePath.c_str(),
                                         nullptr, nullptr, SW_SHOWNORMAL);
  if (reinterpret_cast<INT_PTR>(result) <= 32) {
    error = L"Windows could not start Freebuff. Start it by hand.";
    return false;
  }
  return true;
}

void RestartFreebuff() {
  const FreebuffProcesses processes = FindFreebuffProcesses();
  const bool running = HasFreebuffWindow(processes.pids);
  if (running) {
    const int answer = MessageBoxW(
        g_main,
        L"Restart Freebuff?\n\n"
        L"Freebuff closes and starts again. Save your work first.",
        L"Restart Freebuff", MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2);
    if (answer != IDYES) return;
  }

  std::wstring exePath = InstalledFreebuffPath();
  if (exePath.empty()) exePath = processes.exePath;

  if (running) {
    std::wstring error;
    if (!StopFreebuff(processes.pids, error)) {
      AppendLog(L"Restart failed: " + error);
      MessageBoxW(g_main, error.c_str(), L"Restart failed",
                  MB_ICONERROR | MB_OK);
      return;
    }
    AppendLog(L"Closed Freebuff.");
  }

  if (exePath.empty()) {
    const std::wstring error =
        L"Could not find Freebuff.exe. Start Freebuff by hand.";
    AppendLog(L"Restart failed: " + error);
    MessageBoxW(g_main, error.c_str(), L"Restart failed",
                MB_ICONERROR | MB_OK);
    return;
  }

  std::wstring error;
  if (!StartFreebuff(exePath, error)) {
    AppendLog(L"Restart failed: " + error);
    MessageBoxW(g_main, error.c_str(), L"Restart failed",
                MB_ICONERROR | MB_OK);
    return;
  }

  AppendRestartLog(L"Started Freebuff from " + exePath + L".");
  AppendLog(L"Started Freebuff from " + exePath + L".");
  SetStatus(L"Freebuff started.");
}

void StartScan() {
  const std::wstring input = ReadPath();
  if (input.empty()) {
    MessageBoxW(g_main, L"Select a folder first.", kAppTitle,
                MB_ICONINFORMATION | MB_OK);
    return;
  }

  std::error_code ec;
  fs::path root(input);
  if (!fs::is_directory(root, ec)) {
    MessageBoxW(g_main,
                L"The path is not a folder that exists.\n"
                L"Select a folder and try again.",
                kAppTitle, MB_ICONWARNING | MB_OK);
    return;
  }

  root = root.lexically_normal();
  SetWindowTextW(g_path, root.wstring().c_str());
  ClearRows();

  size_t checked = 0;
  int marked = 0;
  int detached = 0;
  bool capped = false;

  const pf::FolderState rootState = pf::Inspect(root);
  AddRow(root.wstring(), rootState);
  ++checked;
  if (rootState.markerDir) ++marked;
  if (rootState.backupCount > 0) ++detached;

  if (Button_GetCheck(g_recurse) == BST_CHECKED) {
    struct Node {
      fs::path path;
      int depth;
    };
    std::vector<Node> queue;
    queue.push_back({root, 0});

    for (size_t i = 0; i < queue.size(); ++i) {
      if (queue[i].depth >= 3) continue;
      if (checked >= kMaxFolders) {
        capped = true;
        break;
      }
      ec.clear();
      fs::directory_iterator it(
          queue[i].path, fs::directory_options::skip_permission_denied, ec);
      if (ec) {
        ec.clear();
        continue;
      }
      const fs::directory_iterator end;
      while (it != end) {
        const fs::directory_entry entry = *it;
        it.increment(ec);
        const bool stepFailed = static_cast<bool>(ec);
        ec.clear();

        std::error_code entryEc;
        if (!entry.is_directory(entryEc) || entryEc) {
          if (stepFailed) break;
          continue;
        }
        const std::wstring name = entry.path().filename().wstring();
        if (name.empty() || name[0] == L'.' || name == L"node_modules" ||
            name == L"$RECYCLE.BIN" || name == L"System Volume Information") {
          if (stepFailed) break;
          continue;
        }
        std::error_code linkEc;
        if (fs::is_symlink(entry.symlink_status(linkEc))) {
          if (stepFailed) break;
          continue;
        }

        const pf::FolderState state = pf::Inspect(entry.path());
        ++checked;
        if (state.Any()) {
          AddRow(entry.path().wstring(), state);
          if (state.markerDir) ++marked;
          if (state.backupCount > 0) ++detached;
        }

        if (queue.size() < kMaxFolders)
          queue.push_back({entry.path(), queue[i].depth + 1});
        else
          capped = true;

        if (stepFailed) break;
      }
    }
  }

  AppendLog(L"Scan finished. " + std::to_wstring(checked) +
            L" folders checked, " + std::to_wstring(marked) + L" marked, " +
            std::to_wstring(detached) + L" detached.");
  if (capped) AppendLog(L"The scan stopped at " + std::to_wstring(kMaxFolders) +
                        L" folders.");

  if (rootState.markerDir) {
    AppendLog(
        L"This folder belongs to a project. Use Back Up and Detach to free it.");
  } else if (rootState.markerOther) {
    AppendLog(L".freebuff exists here, but it is not a folder.");
  } else if (rootState.backupCount == 0) {
    AppendLog(L"This folder has no marker. Freebuff can use it as a new "
              L"project.");
  }

  if (ListView_GetItemCount(g_list) > 0) {
    ListView_SetItemState(g_list, 0, LVIS_SELECTED | LVIS_FOCUSED,
                          LVIS_SELECTED | LVIS_FOCUSED);
    ListView_EnsureVisible(g_list, 0, FALSE);
  }
  OnSelectionChanged();
}

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------

void Layout() {
  if (!g_main || !g_list) return;
  RECT rc{};
  GetClientRect(g_main, &rc);
  if (rc.right <= 0 || rc.bottom <= 0) return;

  const int m = D(12);
  const int gap = D(8);
  const int rowH = D(28);

  int y = m;
  const int labelW = D(52);
  const int btnW = D(96);
  const int editX = m + labelW + gap;
  int editW = rc.right - editX - m - 2 * (btnW + gap);
  if (editW < D(140)) editW = D(140);

  MoveWindow(g_labelFolder, m, y + D(6), labelW, D(20), TRUE);
  MoveWindow(g_path, editX, y, editW, rowH, TRUE);
  MoveWindow(g_browse, editX + editW + gap, y, btnW, rowH, TRUE);
  MoveWindow(g_scan, editX + editW + btnW + 2 * gap, y, btnW, rowH, TRUE);

  y += rowH + gap;
  const int wDetach = D(184);
  const int wRestore = D(148);
  const int wRepair = D(150);
  const int wOpen = D(120);
  const int right = rc.right - m;

  MoveWindow(g_recurse, m, y + (rowH - D(22)) / 2, D(250), D(22), TRUE);
  MoveWindow(g_open, right - wOpen, y, wOpen, rowH, TRUE);
  MoveWindow(g_restore, right - wOpen - gap - wRestore, y, wRestore, rowH,
             TRUE);
  MoveWindow(g_detach, right - wOpen - gap - wRestore - gap - wDetach, y,
             wDetach, rowH, TRUE);
  MoveWindow(g_repair,
             right - wOpen - gap - wRestore - gap - wDetach - gap - wRepair,
             y, wRepair, rowH, TRUE);

  y += rowH + gap;
  const int statusH = D(24);
  const int logLabelH = D(18);
  const int logH = D(104);
  const int listH = rc.bottom - y - gap - logLabelH - logH - m - statusH;

  const int listW = rc.right - 2 * m;
  MoveWindow(g_list, m, y, listW, listH > D(80) ? listH : D(80), TRUE);

  const int logY = y + (listH > D(80) ? listH : D(80)) + gap;
  MoveWindow(g_labelLog, m, logY, listW, logLabelH, TRUE);
  MoveWindow(g_log, m, logY + logLabelH, listW, logH, TRUE);

  int w1 = D(200);
  int w2 = D(300);
  int w0 = listW - w1 - w2 - D(4);
  if (w0 < D(160)) w0 = D(160);
  ListView_SetColumnWidth(g_list, 0, w0);
  ListView_SetColumnWidth(g_list, 1, w1);
  ListView_SetColumnWidth(g_list, 2, w2);
}

// ---------------------------------------------------------------------------
// User interface
// ---------------------------------------------------------------------------

HFONT CreateUiFont() {
  NONCLIENTMETRICSW metrics{};
  metrics.cbSize = sizeof(metrics);
  if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics,
                            0)) {
    metrics.lfMessageFont.lfHeight = -MulDiv(9, static_cast<int>(g_dpi), 72);
    lstrcpynW(metrics.lfMessageFont.lfFaceName, L"Segoe UI", LF_FACESIZE);
    return CreateFontIndirectW(&metrics.lfMessageFont);
  }
  return static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
}

HWND MakeControl(const wchar_t* type, const wchar_t* text, DWORD style,
                 DWORD exStyle, int id) {
  HWND control = CreateWindowExW(
      exStyle, type, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, g_main,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
      GetModuleHandleW(nullptr), nullptr);
  if (control && g_font)
    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
  return control;
}

void ShowAbout() {
  MessageBoxW(
      g_main,
      L"Freebuff Project Folder Fix\nVersion 1.0\n\n"
      L"Freebuff marks a folder with a .freebuff folder. That marker causes "
      L"the error: This folder already belongs to a project.\n\n"
      L"This program renames the marker to .freebuff.bak-<time>. The folder "
      L"can then open as a new project. Restore Backup puts the marker back.\n\n"
              L"Repair Folder rebuilds a damaged marker or database. Reset Local "
      L"Project Data backs up the whole .freebuff folder and starts a new "
      L"local project.\n\n"
      L"The program deletes no files and uses no network.",
      kAppTitle, MB_ICONINFORMATION | MB_OK);
}

void CreateUi(HWND hwnd) {
  g_main = hwnd;
  g_dpi = QueryDpi(hwnd);
  g_font = CreateUiFont();
  g_face = GetSysColorBrush(COLOR_BTNFACE);

  g_labelFolder = MakeControl(L"STATIC", L"Folder", SS_LEFT, 0, -1);
  g_path = MakeControl(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL,
                       WS_EX_CLIENTEDGE, IDC_PATH);
  g_browse = MakeControl(L"BUTTON", L"Browse...", WS_TABSTOP | BS_PUSHBUTTON, 0,
                         IDC_BROWSE);
  g_scan = MakeControl(L"BUTTON", L"Scan", WS_TABSTOP | BS_DEFPUSHBUTTON, 0,
                       IDC_SCAN);
  g_recurse = MakeControl(L"BUTTON", L"Include subfolders (3 levels)",
                          WS_TABSTOP | BS_AUTOCHECKBOX, 0, IDC_RECURSE);
  g_detach = MakeControl(L"BUTTON", L"Back Up and Detach",
                         WS_TABSTOP | BS_PUSHBUTTON, 0, IDC_DETACH);
  g_restore = MakeControl(L"BUTTON", L"Restore Backup",
                          WS_TABSTOP | BS_PUSHBUTTON, 0, IDC_RESTORE);
  g_repair = MakeControl(L"BUTTON", L"Repair Folder",
                         WS_TABSTOP | BS_PUSHBUTTON, 0, IDC_REPAIR);
  g_open =
      MakeControl(L"BUTTON", L"Open Folder", WS_TABSTOP | BS_PUSHBUTTON, 0,
                  IDC_OPEN);
  g_list = MakeControl(WC_LISTVIEWW, L"",
                       WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL |
                           LVS_SHOWSELALWAYS,
                       WS_EX_CLIENTEDGE, IDC_LIST);
  ListView_SetExtendedListViewStyle(
      g_list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_GRIDLINES);

  LVCOLUMNW col{};
  col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
  col.cx = D(420);
  col.pszText = const_cast<wchar_t*>(L"Folder");
  col.iSubItem = 0;
  ListView_InsertColumn(g_list, 0, &col);
  col.cx = D(200);
  col.pszText = const_cast<wchar_t*>(L"State");
  col.iSubItem = 1;
  ListView_InsertColumn(g_list, 1, &col);
  col.cx = D(300);
  col.pszText = const_cast<wchar_t*>(L"Project ID / backup");
  col.iSubItem = 2;
  ListView_InsertColumn(g_list, 2, &col);

  g_labelLog = MakeControl(L"STATIC", L"Activity log", SS_LEFT, 0, -1);
  g_log = MakeControl(L"EDIT", L"",
                      ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL,
                      WS_EX_CLIENTEDGE, IDC_LOG);

  g_status = CreateWindowExW(
      0, STATUSCLASSNAMEW, L"", WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP, 0, 0, 0,
      0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_STATUS)),
      GetModuleHandleW(nullptr), nullptr);
  if (g_status && g_font)
    SendMessageW(g_status, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);

  AppendLog(L"Select the folder that shows the error: This folder already "
            L"belongs to a project.");
  AppendLog(L"Then click Back Up and Detach. The program renames .freebuff to "
            L"a backup folder. It deletes no files.");

  Layout();
  if (!g_initialPath.empty()) {
    SetWindowTextW(g_path, g_initialPath.c_str());
    StartScan();
  } else {
    SetStatus(L"Select a folder to check.");
  }
}

LRESULT CALLBACK PathEditProc(HWND window, UINT message, WPARAM wParam,
                              LPARAM lParam, UINT_PTR, DWORD_PTR) {
  if (message == WM_KEYDOWN && wParam == VK_RETURN) {
    StartScan();
    return 0;
  }
  if (message == WM_CHAR && wParam == L'\r') return 0;
  return DefSubclassProc(window, message, wParam, lParam);
}

// ---------------------------------------------------------------------------
// Window procedure
// ---------------------------------------------------------------------------

LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam,
                         LPARAM lParam) {
  switch (message) {
    case WM_CREATE:
      CreateUi(hwnd);
      SetWindowSubclass(g_path, PathEditProc, 1, 0);
      DragAcceptFiles(hwnd, TRUE);
      return 0;

    case WM_SIZE:
      if (g_status) SendMessageW(g_status, WM_SIZE, 0, 0);
      Layout();
      return 0;

    case WM_GETMINMAXINFO: {
      auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
      info->ptMinTrackSize.x = D(980);
      info->ptMinTrackSize.y = D(620);
      return 0;
    }

    case WM_CTLCOLORSTATIC: {
      HDC dc = reinterpret_cast<HDC>(wParam);
      if (reinterpret_cast<HWND>(lParam) == g_log) {
        SetBkColor(dc, GetSysColor(COLOR_WINDOW));
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
      }
      SetBkMode(dc, TRANSPARENT);
      return reinterpret_cast<LRESULT>(g_face);
    }

    case WM_COMMAND: {
      const int id = LOWORD(wParam);
      const int code = HIWORD(wParam);
      switch (id) {
        case IDC_BROWSE:
          if (code == BN_CLICKED) Browse();
          return 0;
        case IDC_SCAN:
        case IDC_RECURSE:
          if (code == BN_CLICKED) StartScan();
          return 0;
        case IDC_DETACH:
          if (code == BN_CLICKED) DetachSelected();
          return 0;
        case IDC_RESTORE:
          if (code == BN_CLICKED) RestoreSelected();
          return 0;
        case IDC_REPAIR:
          if (code == BN_CLICKED) RepairSelected();
          return 0;
        case IDC_OPEN:
          if (code == BN_CLICKED) OpenSelected();
          return 0;
        case IDM_EXIT:
          DestroyWindow(hwnd);
          return 0;
        case IDM_ABOUT:
          ShowAbout();
          return 0;
        case IDM_SCAN:
          StartScan();
          return 0;
        case IDM_DETACH:
          DetachSelected();
          return 0;
        case IDM_RESTORE:
          RestoreSelected();
          return 0;
        case IDM_REPAIR:
          RepairSelected();
          return 0;
        case IDM_RESET:
          ResetSelected();
          return 0;
        case IDM_FORGET:
          ForgetSelected();
          return 0;
        case IDM_RESTART:
          RestartFreebuff();
          return 0;
        default:
          break;
      }
      break;
    }

    case WM_NOTIFY: {
      auto* header = reinterpret_cast<NMHDR*>(lParam);
      if (header && header->idFrom == IDC_LIST) {
        if (header->code == LVN_ITEMCHANGED) {
          OnSelectionChanged();
        } else if (header->code == NM_DBLCLK) {
          auto* info = reinterpret_cast<NMITEMACTIVATE*>(lParam);
          if (info->iItem >= 0) OpenSelected();
        }
      }
      break;
    }

    case WM_DROPFILES: {
      HDROP drop = reinterpret_cast<HDROP>(wParam);
      const UINT len = DragQueryFileW(drop, 0, nullptr, 0);
      std::wstring path(static_cast<size_t>(len) + 1, L'\0');
      DragQueryFileW(drop, 0, &path[0], len + 1);
      path.resize(static_cast<size_t>(len));
      DragFinish(drop);
      if (!path.empty()) {
        SetWindowTextW(g_path, path.c_str());
        StartScan();
      }
      return 0;
    }

    case WM_CLOSE:
      DestroyWindow(hwnd);
      return 0;

    case WM_DESTROY:
      ClearRows();
      PostQuitMessage(0);
      return 0;

    default:
      break;
  }
  return DefWindowProcW(hwnd, message, wParam, lParam);
}

HMENU BuildMenu() {
  HMENU bar = CreateMenu();

  HMENU file = CreatePopupMenu();
  AppendMenuW(file, MF_STRING, IDM_SCAN, L"&Scan Folder");
  AppendMenuW(file, MF_STRING, IDM_REPAIR, L"&Repair Folder");
  AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(file, MF_STRING, IDM_DETACH, L"&Back Up and Detach");
  AppendMenuW(file, MF_STRING, IDM_RESTORE, L"&Restore Backup");
  AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(file, MF_STRING, IDM_RESET, L"Reset Local Project &Data...");
  AppendMenuW(file, MF_STRING, IDM_FORGET,
              L"&Forget Saved Freebuff Entry...");
  AppendMenuW(file, MF_STRING, IDM_RESTART, L"Restart &Freebuff");
  AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(file, MF_STRING, IDM_EXIT, L"E&xit");
  AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(file), L"&File");

  HMENU help = CreatePopupMenu();
  AppendMenuW(help, MF_STRING, IDM_ABOUT, L"&About");
  AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(help), L"&Help");

  return bar;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand) {
  INITCOMMONCONTROLSEX controls{};
  controls.dwSize = sizeof(controls);
  controls.dwICC = ICC_WIN95_CLASSES | ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES;
  InitCommonControlsEx(&controls);

  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (argv) {
    if (argc > 1 && argv[1][0] != L'\0')
      g_initialPath = argv[1];
    LocalFree(argv);
  }
  HICON appIcon = static_cast<HICON>(LoadImageW(
      instance, MAKEINTRESOURCEW(1), IMAGE_ICON,
      GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_SHARED));
  HICON appSmallIcon = static_cast<HICON>(LoadImageW(
      instance, MAKEINTRESOURCEW(1), IMAGE_ICON,
      GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
      LR_SHARED));
  if (!appIcon) appIcon = LoadIconW(nullptr, IDI_APPLICATION);
  if (!appSmallIcon) appSmallIcon = appIcon;

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.style = CS_HREDRAW | CS_VREDRAW;
  wc.lpfnWndProc = WndProc;
  wc.hInstance = instance;
  wc.hIcon = appIcon;
  wc.hIconSm = appSmallIcon;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
  wc.lpszClassName = kWindowClass;
  if (!RegisterClassExW(&wc)) return 1;

  // The controls grow with the display scaling, so the start window must grow
  // too. Otherwise the second button row overlaps at 125% or more.
  UINT startupDpi = 96;
  HDC screen = GetDC(nullptr);
  if (screen) {
    const int screenDpi = GetDeviceCaps(screen, LOGPIXELSX);
    if (screenDpi > 0) startupDpi = static_cast<UINT>(screenDpi);
    ReleaseDC(nullptr, screen);
  }

  int startupWidth = MulDiv(1090, static_cast<int>(startupDpi), 96);
  int startupHeight = MulDiv(760, static_cast<int>(startupDpi), 96);
  RECT workArea{};
  if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0)) {
    const int margin = MulDiv(24, static_cast<int>(startupDpi), 96);
    const int availableWidth = workArea.right - workArea.left - margin;
    const int availableHeight = workArea.bottom - workArea.top - margin;
    if (startupWidth > availableWidth) startupWidth = availableWidth;
    if (startupHeight > availableHeight) startupHeight = availableHeight;
  }
  const int minimumWidth = MulDiv(980, static_cast<int>(startupDpi), 96);
  const int minimumHeight = MulDiv(620, static_cast<int>(startupDpi), 96);
  if (startupWidth < minimumWidth) startupWidth = minimumWidth;
  if (startupHeight < minimumHeight) startupHeight = minimumHeight;

  HWND window = CreateWindowExW(
      0, kWindowClass, kAppTitle, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
      CW_USEDEFAULT, CW_USEDEFAULT, startupWidth, startupHeight, nullptr,
      BuildMenu(), instance, nullptr);
  if (!window) return 1;
  if (appIcon)
    SendMessageW(window, WM_SETICON, ICON_BIG,
                 reinterpret_cast<LPARAM>(appIcon));
  if (appSmallIcon)
    SendMessageW(window, WM_SETICON, ICON_SMALL,
                 reinterpret_cast<LPARAM>(appSmallIcon));

  ShowWindow(window, showCommand);
  UpdateWindow(window);

  MSG msg{};
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    if (!IsDialogMessageW(window, &msg)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  }

  CoUninitialize();
  return static_cast<int>(msg.wParam);
}
