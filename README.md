# Git Workspace

Git and Git LFS for Unreal Editor, working the way Unreal's revision control already works:

- **Check out** an asset and Git Workspace takes its Git LFS lock, so nobody else edits it at the same time.
- **Check in** (Submit Content) commits the files you choose, pushes them and releases their locks.
- **Pull** brings in your team's commits and reloads the assets that changed.
- **Revert** throws away your changes (keeping a backup) and gives the lock back.

Artists never need to leave those flows. For everything else there is the **Git panel**: staging, commits, history, branches, stashes and locks.

New to Git Workspace? The [manual](Docs/Manual.md) walks through everyday use.

> **Status: 4.0.0-alpha.** Built and tested on Unreal Engine 5.8 and 5.9 on macOS (Apple Silicon). Windows and Linux share the same code but have not been tested yet: a first Windows build stopped on two compile errors, both fixed since, and nothing has been linked or run there.

## Requirements

- Unreal Engine 5.8 or 5.9.
- [Git](https://git-scm.com/) 2.38 or newer. Git Workspace checks the version when it connects.
- [Git LFS](https://git-lfs.com/) 3.x installed and set up once with `git lfs install`. Git Workspace uses the Git LFS that comes with your Git installation; it does not ship its own.
- For locking: a Git LFS server with the [locking API](https://github.com/git-lfs/git-lfs/blob/main/docs/api/locking.md), such as GitHub, GitLab, Gitea or Bitbucket.
- Credentials that work without prompting in a terminal (a credential manager, or SSH keys). Background checks never ask for a password; actions you start yourself, such as Push, may show your credential manager.

## Install

1. Put the plugin in your project's `Plugins/UEGitPlugin` folder (for example as a Git submodule) and build the editor.
2. Enable **Git Workspace** in **Edit > Plugins** and restart the editor. Unreal's own **Git** plugin stays available next to it.
3. In the status bar, open **Revision Control > Connect to Revision Control**, choose **Git Workspace** and accept. Git is found automatically; set its path in the same dialog if needed.

**Replacing a plugin named GitSourceControl** (Project Borealis' Git LFS 2 plugin, or a build of this one from before it was renamed): replace its folder with this one, then in your `.uproject` change the plugin's `"Name"` from `"GitSourceControl"` to `"GitWorkspace"`, or enable Git Workspace in **Edit > Plugins**. The provider choice and settings carry over; **Git LFS 2** becomes Git Workspace automatically.

## Set up the project

Track Unreal packages with Git LFS and mark them `lockable` in `.gitattributes`:

```gitattributes
*.uasset filter=lfs diff=lfs merge=lfs -text lockable
*.umap filter=lfs diff=lfs merge=lfs -text lockable
```

Ignore generated folders in `.gitignore` (`Binaries/`, `DerivedDataCache/`, `Intermediate/`, `Saved/`).

`lockable` is what turns on Check Out: files without it stay freely editable. When the project uses locks, Git Workspace offers once to turn on **Editor Preferences > Loading & Saving > Prompt for checkout on asset modification**, so Unreal asks to check out an asset the moment you start editing it. Turn it on for everyone on the team.

## Everyday use

The status bar shows what needs doing, next to Unreal's own revision control status:

| Button | What it does |
| --- | --- |
| **main** (your branch) | Opens the Git panel. |
| **Pull 3** | Gets 3 new commits. Unreal saves your work, updates the files and reloads the assets that changed. |
| **Check in 2** | Opens Unreal's Submit Content dialog for your 2 changed assets. |
| **Push 1** | Publishes a commit you made earlier (for example from the Git panel). |

**Editing.** When you start editing a lockable asset, Unreal asks to check it out; Git Workspace takes the lock. If someone else holds it, the Content Browser shows who, and Check Out is refused. If you took the lock yourself in another clone, worktree or computer, the asset shows **Locked by you elsewhere**: right-click it and choose **Claim Lock** (Check Out does the same) to save and check it in from this copy; nothing is sent to the server, so stop editing it in the other copy. Saving never talks to the server: when you save an asset you have not checked out, Unreal's own dialog offers Check Out or Make Writable. Right-click assets in the Content Browser for **Lock** (the same as Check Out) and **Unlock**, which releases your locks and keeps your changes (lock again before checking them in); on a folder they act on every asset in it, and say how many. Checking out many files at once (a folder, say), and releasing their locks, shows a progress bar in Unreal's status bar after a few seconds.

**Checking in.** Check in commits exactly the files you leave ticked in the Submit dialog, using your description as the commit message, then pushes and releases their locks. Tick **Keep files checked out** to keep the locks. New assets are added when you check them in. If a teammate pushed first, your commit is kept and Git Workspace tells you to Pull and push again; your locks stay. Like Push, it does not push while one of your unpushed commits changes (or deletes) a file someone else has locked; files your branch got from a teammate by merging or rebasing are on the server already and never count. If your branch is not on the server yet, Check in asks before publishing it; say no and nothing is checked in.

**Pulling.** Pull fetches, then fast-forwards, or rebases your unpushed commits on top of the new ones (or merges them, if you choose that in the Git panel's Pull dialog). Your local edits stay: one to a file that also changed on the server is combined with the server's version. Pull stops before changing anything when the two cannot be combined (an asset, or the same lines), or when your unpushed commits would conflict. A rebase never rewrites commits that are already on the server: when some of yours are, on another branch (after lean branching's Finish, say), Pull merges instead and says so. When C++ code, config or plugins changed, it tells you to rebuild and restart.

**Reverting.** Revert restores the last committed version, keeps a copy of what it overwrote in `Saved/GitSourceControl/Backups` and releases the lock unless a commit you have not pushed still needs it.

**Badges.** The Content Browser shows checked-out (locked by you), locked by someone else, locked by you elsewhere, newer version on the server, new, modified and deleted files.

## The Git panel

Open it with **Window > Git**, the branch button in the status bar, **Revision Control > Git Panel**, or **Show in Git Panel** on assets in the Content Browser.

- **Toolbar**: switch, create or publish branches (a space typed in a new branch's name becomes a dash); see how far ahead or behind you are and when the server was last checked; **Fetch**, **Pull** and **Push**. Pull opens a dialog: choose the remote and branch to pull (your branch's upstream unless you pick another), whether to rebase your unpushed commits or merge, and whether to stash and reapply local changes that are in the way. The status bar's Pull uses the same two choices without asking. Push sends your commits to a branch with your branch's name, never to an upstream with another name (such as `origin/main` for a feature branch made from it). A push that would create a branch on the server, or change the branch yours follows, asks first; **Publish** is its own confirmation. Running Git commands show here with a Cancel button, and failures show in a banner with a link to the log. Locking or releasing several files counts them here ("Locking files: 3 of 12"); Cancel stops after the file in hand.
- **Changes**: two lists, **Changes** on top and **Staged** below (plus **Conflicts** above them when there are any), each with its own colored title bar. Drag the Staged title bar up or down to share the height between them; the split is remembered. A title bar's button stages or unstages the files selected in its list, or every file it lists when none is selected. Rows show asset and actor names and who holds each lock, and the details show the selected file; a text file's changes show below its details. Stage what you want to commit, describe it, and choose **Commit**. The message's first line is its summary and the lines below it its description; Git Workspace puts in the blank line Git needs between them (Submit Content too). To push as well, hold Alt (Option on macOS) over the button: it becomes **Commit and push**. Right-click for Compare, History, Show in Content Browser, Show in Finder (Explorer on Windows), Lock, Claim lock, Unlock and Discard changes.
- **History**: commits on your branch and on the branch it follows on the server, searchable by summary, author or commit id. A graph shows how the commits connect, as in other Git clients: your branch's line is blue and its server copy's purple, and each merged branch gets a line of its own (a search, which leaves commits out, hides it). A blue label marks your branch's commit and a purple one where its server copy is (as of the last fetch), side by side while the two are in step; ↑ marks commits not pushed yet and ↓ commits on the server that are not in your branch yet. Uncommitted changes are a row above your branch's commit, a ring on its line: orange while some are not staged, green when all are, red with conflicts; double-click it (or press Enter) to show them in the Changes tab. Dates read "Today at 9:15 am", "Yesterday at 2:30 pm" or "3 Nov at 1:15 pm", in local time. The newest 200 commits are listed; **Load more** goes further back. Select a commit to see its files, and a text file to see how the commit changed it.
- **Stashes**: put your changes aside (optionally with new files), then restore, apply or delete stashes. Search them by name. To put only some files aside, select them in Changes, or assets or folders in the Content Browser, and choose **Stash…** from the right-click menu. A level stashed from the Content Browser takes its World Partition actors with it.
- **Locks**: every lock on the server, yours first, searchable by file or owner. Release your own locks, or someone else's when they cannot. Locks you took in another clone, worktree or computer show as **You, elsewhere**; select them and **Claim** to use them in this copy.

Files stored through Git LFS carry a small **LFS** tag after their name, in Changes and in a commit's or stash's files. Every file list shows files in their folders. Folders that only hold one folder share a row (`Source/Demo`), and World Partition actors sit under their level, without the hash folders. Selecting a folder selects its files: Stage, Discard, Lock and Release act on all of them. Alt+click a folder (Option+click on macOS), or Shift+click its arrow, to open or close everything in it. The folder button next to each search box switches every list between folders and one list of paths.

Every list's right-click menu (and the details in Changes) can show a file where it lives. **Show in Content Browser** appears for assets and folders inside a content folder: a World Partition actor shows its level, and a deleted asset the folder it was in. **Show in Finder** (**Show in Explorer** on Windows) works for any file or folder, inside or outside content folders, and opens one window per folder; a deleted file shows the nearest folder that still exists.

Each tab has a search box (Ctrl+F); matches are highlighted and their folders open. The files of a commit or stash have their own filter.

Text changes are colored: added lines green, removed lines red, and in an edited line the part that changed is highlighted. Each line shows its old and new line number; select lines and press Ctrl+C to copy them. **Wrap lines**, above each diff next to the count of added and removed lines, wraps long lines instead of scrolling sideways, in every diff view. **Compare** (Ctrl+D) opens the same view in its own window. For Unreal assets, Compare opens Unreal's own diff instead: Blueprints (including Animation and Widget Blueprints), materials, data tables, curves, behavior trees and other types with a diff view show their own comparison, and other assets open as text in the **Tool for diffing text** set under Editor Preferences > Loading & Saving. New and deleted assets, and World Partition actors on their own, cannot be compared.

**Staging lines.** A text file's diff in Changes can stage part of the file. Select lines (drag over them, click and Shift+click, or click a hunk's header for the whole hunk) and buttons appear beside them: **Stage lines** and **Discard lines…** for a file in Changes, **Unstage lines** for one in Staged; the right-click menu has them too. While the diff has focus, Space or Ctrl+S stages or unstages the selected lines and Delete discards them. Only the selected added and removed lines change, whole lines at a time; an edited line is a removed line and an added one, so select both to stage the edit. Discarding asks first and keeps a copy of the file in `Saved/GitSourceControl/Backups`. New files work too: discarding every line of one deletes it. Binary files, files stored through Git LFS or another filter, conflicts, submodules and text that is not UTF-8 are staged whole.

Switching branches and restoring stashes refuse to overwrite local edits, download Git LFS files first, and reload any open assets that change.

**Lean branching.** When your `main` (or `master`, or `develop`) follows a branch on the server, the branch menu has Fork's three shortcuts for working on a branch of your own:

- **Start branch on main…** creates a branch from the newest main (your `main` or `origin/main`, whichever is ahead) and switches to it. Your uncommitted changes come along.
- **Sync (rebase on origin/main)** fetches, then replays your branch's commits on top of `origin/main`, setting local changes aside meanwhile, as Pull does. If the branch is on the server, its copy there is moved to the rebased commits (a push with lease), and commits you had not pushed stay unpushed. Sync stops before changing anything when someone else pushed to your branch (Pull first), or when your commits are also on another branch on the server. On main itself, Sync is a Pull with rebase.
- **Finish (merge into main)…** puts your branch's commits on main and switches to main: one commit just moves main forward, more are joined by a merge commit. Your branch must contain `origin/main` (Sync first), and main must have no unpushed commits of its own. No file changes, so nothing reloads, and nothing is pushed until you push main.

| Key | Action |
| --- | --- |
| Ctrl+F | Search the current tab |
| Space or Ctrl+S | Stage or unstage the selected files, or the selected lines of a diff |
| Enter / double-click | Compare an edited file (in History, a commit's file), or open a new one; open or close a folder |
| Left / Right | Close or open a folder (with Shift: everything in it) |
| Ctrl+D | Compare with the last commit (in History, with the version before the commit), in its own window |
| Ctrl+C | Copy the selected lines of a diff, the selected files' paths, or the selected commit's id |
| Delete | Discard changes to the selected files, or to the selected lines of a diff; delete the selected stash (both ask first) |
| Ctrl+Enter | Commit (Ctrl+Shift+Enter: commit and push) |
| F5 | Refresh |
| Ctrl+1 … Ctrl+4 | Changes, History, Stashes, Locks |

On macOS, use Cmd instead of Ctrl. Right-click menus show each entry's shortcut beside it.

## Settings

**Revision Control > Change Revision Control Settings** (per project):

- **Git executable**: leave empty to find it automatically.
- **Use Git LFS locks**: turn Check Out locking on or off for this project.
- **Lock server remote**: the remote whose LFS server holds locks; empty uses the branch's upstream remote (usually `origin`).

**Editor Preferences > Revision Control > Git Workspace** (per user): how often status, locks and the server are checked (background fetching can be turned off), whether Check in pushes, how Pull treats your unpushed commits and local changes, how many revert backups to keep and for how long, whether the Git panel shows folders, and whether diffs wrap long lines.

## Troubleshooting

- **"… is locked by …"**: someone else holds the lock. Ask them to check in or release it; the Git panel's Locks tab can force-release it if they cannot. When a push says this, one of your own unpushed commits changes that file; work merged in from the server does not count.
- **"Locked by you elsewhere"**: you took the lock in another copy of the project (a clone, a worktree or another computer). **Claim lock** (Content Browser, or the Git panel's Changes and Locks tabs) or Check Out takes it over for this copy without contacting the server. The other copy may still treat the lock as its own, so finish or drop the work there.
- **"The server has newer commits"**: your commit was kept locally. Pull, then Push.
- **"Nothing was changed: you have local changes …"** during Pull or a branch switch: check in, stash or revert those files first. Pull combines your edit with the server's when it can; it cannot for assets, or when both changed the same lines.
- **Fetch or push fails with an authentication error**: make sure `git fetch` works in a terminal for this repository without prompting. Background checks never prompt; they back off and retry.
- **"The lock server could not be reached over SSH"**: ssh could not connect or sign in, and the message ends with what ssh said. After one more try the other files are not sent, so a server refusing connections is not asked again for each. "Connection closed by remote host" or "Connection reset" usually means the server is turning connections away for a while (many servers limit how many come at once, or block an address after failed sign-ins): wait a minute, then try again. "Permission denied (publickey)" means ssh found no key the server accepts: check that `ssh -T` to the server works in a terminal, with your key loaded in your SSH agent. If SSH keeps failing, Git LFS can reach most servers over HTTPS with a credential manager instead, while Git itself keeps using SSH: set `lfs.url` to the repository's HTTPS address followed by `/info/lfs`, for yourself with `git config lfs.url <address>`, or for everyone in a committed `.lfsconfig`.
- **"Another git process seems to be running"** or a stale `index.lock`: close other Git tools working on this repository. If none are running, delete `.git/index.lock`.
- **Offline**: editing and saving keep working. Lock owners shown are the last known ones, with their age; Check Out and Pull fail with a clear message until the server is back.
- **Git LFS not installed**: install Git LFS and run `git lfs install`. The revision control status tooltip shows the Git and Git LFS versions in use.

Detailed messages are in **Window > Message Log > Revision Control** (or via **Show log** in notifications).

## Known limitations

- Tested on macOS only so far.
- Conflicts are not resolved inside Unreal: use a Git client, then mark files resolved.
- No cherry-pick or interactive rebase.
- Syncing to a specific revision is not supported; use branches instead.
- Submodules show up as changes but are not managed.

## Development

The plugin's automation tests are named `GitWorkspace.*`. They create disposable repositories (and a loopback Git LFS server, which runs on the engine's own Python) and never touch your project's repository. Run them from the Session Frontend, or headless:

```bash
UnrealEditor-Cmd YourProject.uproject -unattended -nullrhi -ExecCmds="Automation RunTests GitWorkspace" -TestExit="Automation Test Queue Empty"
```

`GitWorkspace.Panel.Screenshots` only runs in an editor that renders; it saves images of the Git panel to `Saved/Automation/GitWorkspace/Screenshots`. `GitWorkspace.Editor.NativeFlows` drives Unreal's own check out, check in, revert and sync helpers; it only runs in a disposable project with its own repository and lock server (the development project's `Scripts/dev.sh e2e`, or `Scripts\dev.cmd e2e` on Windows, prepares one).

Visual Studio rejects a parameter or local variable named like a data member its class inherits, such as `Tag` in a Slate widget; clang accepts it. On a Mac, the development project's `Scripts/dev.sh check` builds the editor and lists such names before a Windows build stops on them. It first lists widget arguments of a plain type, such as a `bool`, declared with `SLATE_ARGUMENT` and no default: a widget made without one reads leftover memory, which can differ from one platform to another.

To build a plugin package for your platform (Windows, macOS or Linux), see [Packaging](Docs/Packaging.md).

## Credits and licence

Git Workspace continues the work of:

- [Sébastien Rombauts](https://github.com/SRombauts/UE4GitPlugin), the original Unreal Git integration.
- [Project Borealis](https://github.com/ProjectBorealis/UEGitPlugin), the Git LFS locking provider.
- [Mighty Games Group](https://github.com/MightyGamesGroup/UEGitPlugin), whose Unreal Engine 5.8 fork this version started from.

MIT licence; see [LICENSE.txt](LICENSE.txt). Please report issues on [GitHub](https://github.com/anadin/UEGitPlugin/issues).
