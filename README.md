# Freebuff Project Folder Fix

Tihs is a small program that attempts to repair a local Freebuff project folder and frees it from an old marker. 

## Errors this program addresses

### "This folder already belongs to a project. Open that project instead."

Freebuff marks a folder as a project with a `.freebuff` folder. That folder
holds a `project-id` file. When the marker is in the folder and you try to make
a new project there, Freebuff shows this error.

`Back Up and Detach` renames the marker to `.freebuff.bak-<date>-<time>`. The
folder can then open as a new project. `Restore Backup` puts the newest marker
back.

### "Couldn't open local folder. Please try again."

Freebuff 0.0.211 opens a local folder only when these local conditions are
true:

1. The folder exists, is a folder, and you can read and write it.
2. `.freebuff/project-id` is a lowercase version 4 UUID with variant 8, 9, a
   or b. Another shape makes Freebuff refuse the folder.
3. `.freebuff/desktop-v2.db` can be read. A damaged file stops the open.
4. The folder is on the local disk. Freebuff cannot keep its database on a
   network share or a cloud-sync placeholder.

`Repair Folder`:

1. Tests that the folder is writable.
2. Clears read-only attributes on the marker.
3. Keeps a valid `project-id`.
4. Backs up a missing, damaged or wrongly shaped marker, then writes a new
   marker with a new version 4 `project-id` and the normal `.gitignore`.
5. Restores `.freebuff/.gitignore` when it is missing.
6. Moves a damaged `desktop-v2.db` (and its `-wal`/`-shm` files) to
   `desktop-v2.db.bak-<time>` inside `.freebuff`. Freebuff then makes a new
   database. Tabs and history stay in the moved file.
7. Warns when the folder is on a network drive.

### The saved entry in Freebuff

A new project-id does not always fix the error. Freebuff 0.0.211 also keeps a
saved project list in
`%USERPROFILE%\.config\freebuff-desktop\state.json`. While that list has an
entry for the folder, the "New project" route refuses the folder with
"This folder already belongs to a project. Open that project instead." The web
page hides that error behind "Couldn't open local folder. Please try again."

`File > Forget Saved Freebuff Entry` removes only this folder's entry from
that list. It backs up `state.json` to `state.json.bak-<time>` first. The
folder and its `.freebuff` marker do not change. Close Freebuff completely
before you use this option.

If you want a fresh local project, also use `File > Reset Local Project Data`.
That option backs up the whole `.freebuff` folder to `.freebuff.bak-<time>` and
writes a fresh marker. Local chats of the old project stay in the backup.

`File > Restart Freebuff` closes Freebuff and starts it again. If Freebuff is
not running, it starts it. Use it after a repair or after you forget the saved
entry. Save your work first: the restart closes the open Freebuff window. It
closes only the main window. It finds the main window by its frame, not by its
title: the window must be resizable and it must have a minimize box and a
maximize box. If two windows match, it uses the one that Freebuff opened first.
It does not close preview or dialog windows. It waits only for the process that
owns that window. A command-line Freebuff
process does not make it time out.

When the project database is damaged and the Freebuff main window is open,
`Repair Folder` closes Freebuff, moves the database, and starts Freebuff again.
It asks before it closes anything. Save your work first. It uses the same main
window check as Restart. A command-line Freebuff process has no window, so it
does not stop the repair.

The program deletes no files and uses no network.

## Build

Needs MinGW-w64 (`g++` and `windres`).

    bash build.sh

The result is `ProjectFolderFix.exe`. It is a static program: it needs no extra
DLLs. It needs only the Windows system libraries.

## Use

1. Run `ProjectFolderFix.exe`.
2. Click `Browse...` and select the folder that shows the error. You can also
   drag the folder onto the window, or pass the path as an argument.
3. Click `Scan`. The list shows the marker state of the folder.
4. For the "already belongs" error, click `Back Up and Detach` and confirm.
5. For the "Couldn't open local folder" error, click `Repair Folder`. If the
   tool must move a damaged database while Freebuff runs, it asks to close and
   restart Freebuff. Otherwise, close Freebuff first.
6. If it still fails, close Freebuff and click
   `File > Forget Saved Freebuff Entry`. Start Freebuff and add the folder
   again. If you also want a fresh project, use `File > Reset Local Project
   Data` first.
7. `Restore Backup` puts the newest marker backup back.
8. `File > Restart Freebuff` closes and starts Freebuff. Use it after a repair
   or after a Forget action.

`Include subfolders (3 levels)` finds stray markers in child folders. It skips
hidden folders, `node_modules`, the recycle bin and system folders.
