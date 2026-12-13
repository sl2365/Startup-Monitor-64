# Startup Monitor 64

<div align="center">

[![Release](https://img.shields.io/github/v/release/sl2365/Startup-Monitor-64?style=for-the-badge-square&color=orange)](https://github.com/sl2365/Startup-Monitor-64/releases/latest/download/StartupMonitor64.rar)
[![Release Date](https://img.shields.io/github/release-date/sl2365/Startup-Monitor-64?style=for-the-badge-square&color=yellow)](https://github.com/sl2365/Startup-Monitor-64/releases)
[![Latest Asset Downloads](https://img.shields.io/github/downloads/sl2365/Startup-Monitor-64/latest/StartupMonitor64.rar?style=for-the-badge-square&label=downloads-latest&displayAssetName=false&color=blue)](https://github.com/sl2365/Startup-Monitor-64/releases/latest)
[![Total Downloads](https://img.shields.io/github/downloads/sl2365/Startup-Monitor-64/total?style=for-the-badge-square&label=downloads-total&color=blue)](https://github.com/sl2365/Startup-Monitor-64/releases)

</div>

## Overview

This Windows tray application monitors system startup locations, scheduled tasks, and registry entries for changes or new items. It alerts the user to new startup entries, lets the user approve or deny them, and provides options for logging and deletion. All configuration and log files are stored in a dedicated `App` folder within the application's directory, making it fully portable.

The app can be used to monitor any custom location added by the user, so this could serve as an app monitor, checking for realtime changes in folders or registry locations.

For a quicker response, please post bug reports and FR's on the [PortableFreeware](https://www.portablefreeware.com/forums/viewtopic.php?t=26600) forum.

---

## Features

- **Monitors**:
  - User-specified startup folders (e.g. Startup menus).
  - Scheduled tasks (Windows Task Scheduler).
  - Registry locations (configured keys and their direct values).
  - Locations can be enabled/disabled on a per-item basis.
  - Folder and Registry scans are non-recursive.
- **Scheduled Task management**:
  - Enable or disable existing Windows tasks from Base Tasks or concrete task entries in Allowed.
  - Supports single-task and multi-checkbox operations, confirmation and per-task results.
  - Shows the Windows enabled/disabled state of concrete tasks in Base Tasks and Allowed.
  - Task scan failures are logged instead of being treated as successful empty scans.
- **Allows/Denies**:
  - New entries alert the user with a review GUI.
  - User can allow (approve) or deny (block/delete) new items.
  - Denied items are deleted after confirmation.
  - Manual rule additions. [See warning and instructions.](Allowed_Denied_Rules.md)
- **Persistence**:
  - Baseline snapshot on first run (never updated except on settings reset).
  - Tracks Allowed and Denied items separately for user decisions.
- **Logging**:
  - All actions are logged to `Log.ini`.
- **Tray Menu**:
  - Settings
  - Open App Folder
  - Pause Monitoring
  - Exit

---

## Folder and File Structure

All files are created in:  
`[AppFolder]\App`

| File Name           | Purpose                                                                   |
|---------------------|---------------------------------------------------------------------------|
| Allowed.ini         | User-allowed startup/scheduled task items                                 |
| Denied.ini          | User-denied startup/scheduled task items                                  |
| Log.ini             | Log of all actions (Last 30 days)                                         |
| Settings.ini        | App settings/configuration                                                |
| BaseStartup.ini     | Baseline snapshot of startup items at first run                           |
| BaseTasks.ini       | Baseline snapshot of scheduled tasks at first run                         |
| Locations.ini       | List of monitored locations (folders and registry keys)                   |

---

## Usage

1. **First Run**  
   - Creates the `App` folder and all required files with default values.
   - Takes baseline snapshots of startup folders and scheduled tasks when persistent baselines are enabled. A failed task enumeration is logged and does not create a task baseline.

2. **Monitoring**  
   - The app polls monitored locations at the interval set in Settings GUI: MonitorTime, default: 3000ms. The longer the time, the less resources required.
   - Finds new items, compares them to baseline and Allowed/Denied lists, reports to user.
   - Scheduled tasks are scanned at their own interval (default: 60000 ms). Tasks do not need to run before being detected. Enable **Monitor Scheduled Tasks** in Options.
   - SM64 uses the Windows Task Scheduler interface via `schtasks.exe`; portable use does not require installation in Program Files or running as SYSTEM. The application requests administrator permission. Its `App` folder must be writable.
   - If scheduled tasks are missing, check `TASK_SCAN` and `TASK_SCAN_ERROR` in the Log tab. If a task baseline could not be created, look for `TASK_BASELINE_ERROR`.
   - Do not add `C:\Windows\System32\Tasks` or Task Scheduler's internal TaskCache Registry keys as a workaround. Denying those objects directly can interfere with Windows Task Scheduler.

3. **Review GUI**  
   - New or changed items open a review dialog with checkboxes:
     - **CHECKED**: Item will be added to Allowed.ini (approved)
     - **UNCHECKED**: Item will be added to Denied.ini (blocked/deleted)
   - Denied items are deleted on clicking Apply.
   - Export List: This exports a full list of items shown in the Review GUI.
   - NOTE: This window is only displayed depending on the setting: Review denied items again. see below.

4. **Tray Menu Functions**
   - Left-click opens settings window
   - Right-click shows context menu:
     - Settings
     - Open App Folder
     - Pause Monitoring
     - Exit

---

## Customising Monitored Locations

---

# Settings GUI – Options & Functionality

The Settings GUI features several tabs that allow for detailed configuration and management of monitored startup items. Use the Settings window which covers all functionality. Just left-click the tray icon to open Settings. Here, you can configure monitoring behaviour, baseline creation, logging preferences, review window size, and manage advanced lists such as Locations, Allowed, and Denied.

---

### **1. Options Tab**

| Option | Description | Values / Range |
|---|---|---|
| **Monitor Interval**           | Set scan interval of Startup locations. | 1000–60000 ms (1–60 sec) |
| **Tasks Scan Interval**        | Set scan interval of Scheduled Tasks. | 10000–3600000 ms (10sec–1hr) |
| **Review Window Width**        | Sets the initial width of new Review dialogs, not the main Settings window. | 400–1600 logical pixels |
| **Review Window Height**       | Sets the initial height of new Review dialogs, not the main Settings window. | Calculated minimum–900 logical pixels (shown in Options) |
| **Clear Log on Start**         | Create a new log file on each startup. | (On/Off) |
| **Create Persistent Baseline** | Creates a baseline of existing startup items on first run to reduce false alerts. | (On/Off) |
| **Monitor Scheduled Tasks**    | When enabled, scheduled tasks are included in the monitoring process. | (On/Off) |
| **Monitor Registry Locations** | Monitors registry keys for startup programs. Disable for folder monitoring only. | (On/Off) |
| **Review items selected by default** | Detected items checkboxes are auto checked, or not. | (On/Off) |
| **Review denied items again**  | CHECKED: Displays whenever new items detected. UNCHECKED: Only displays if an item isn't in Allowed or Denied list.	| (On/Off) |
| **Theme**                      | Sets the skin theme. Explicit Light/Dark uses a built-in Qt style fallback if the platform cannot apply the requested theme. | Light, Dark, System |
| **Reset to Defaults**          | Restores all settings to their default values. | Button |
| **Settings Folder**            | Opens application settings folder for manual review or backup. | Button |
| **Pause Monitoring**           | Works in tandem with Tray Menu to pause the motioring of all locations/tasks. | (On/Off) |

**Review window sizing:** These dimensions apply to the next new Review dialog after applying the Options settings. If editing `App/Settings.ini` manually, exit Startup Monitor first, then restart it. Sizes are in Qt logical (DPI-independent) pixels. The Review window opens on the screen containing the mouse pointer and is fitted to that screen's available work area, including its window frame. The saved dimensions are not changed. Qt applies Windows display scaling automatically. The Review action buttons stay visible at the bottom, and the minimum height reserves space for the table header, five complete rows and the horizontal scrollbar, using the current style and font sizes. Only the table scrolls on normal screens. On exceptionally short/high-DPI work areas where five rows cannot fit, the body can scroll to keep the buttons accessible. The minimum height is rounded up to a multiple of 50 logical pixels, normally at least 300, unless the available work area cannot accommodate it. Options displays and validates the same minimum height enforced by the Review window; older values below the minimum are raised in the Options field without saving until Apply. On a different monitor or with a different theme, the actual minimum can vary. The normal maximum requested height is 900 logical pixels, or the calculated minimum if that is larger. The main Settings window is not affected. It has a standard maximise/restore button and remembers only whether it was maximised when closed. Otherwise it opens at the existing default size (920 × 640 logical pixels, subject to layout constraints). Closing saves only the maximised-state preference, not pending Options or Locations edits. Click **Test** beside the Review dimensions to preview the real Review layout using the values currently entered, without applying settings or creating startup entries. The preview contains six fictional items; Apply and Cancel close it without changing monitoring or policy. The Test title shows the initial actual size and, when it differs, the requested size followed by an arrow to the actual size.

**NOTE:** Please be aware that all settings are saved immediately. The only things that aren't are changes to the fields on the Options tab and Reset to Defaults. These require clicking Apply, this will then save and exit. Click Cancel to ignore these changes.

---

### **2. Locations Tab**
**Use Locations Tab** to tailor what areas of the system are monitored. Add, remove, or edit to suit your needs. You can use this to monitor any folder or registry key for changes, other than startup.
 
Manage the folders and Registry keys that are monitored for changes. Each folder is scanned for its direct files and each Registry key for its direct values; subfolders and subkeys are not scanned recursively. Scheduled Task monitoring is controlled separately on the Options tab. Unticking a Location stops monitoring it, not the underlying Windows startup mechanism.

**How to Use:**

- **List View:** See all locations currently being monitored. Use checkboxes to enable/disable that item. Changes saved immediately.

- **Context Menu:** Right click the list view to access options.
  - **Edit:** Modify an existing location's settings. Right Click a list view item, select Edit, then the edit field appears below. Make your changes and click the Edit button to save.
  - **Remove:** Remove a location if you no longer wish to monitor it. A confirmation message appears at the bottom of the window with OK/Cancel buttons.
  - **Refresh:** Likely not necessary, added to facilitate refreshing the view in case auto-refresh fails.
  - **Add Folder:** Browse to a folder and add it to your monitoring list.
  - **Add Registry Path:** Add a new registry startup location to monitor. Use the "Open RegEdit" from the context menu, then use RegEdit to browse to your location. Copy the desired path into the edit field, then click "Add Path" button to add to the list.
  - **Open RegEdit:** Use this to locate registry locations you want to add as a monitored location.
---

- **Default Locations:**
```
[Folders]
C:\ProgramData\Microsoft\Windows\Start Menu\Programs\Startup\
C:\Users\<Username>\AppData\Roaming\Microsoft\Windows\Start Menu\Programs\Startup

[Registry]
HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Run
HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\RunOnce
HKEY_LOCAL_MACHINE\Software\Microsoft\Windows\CurrentVersion\Run
HKEY_LOCAL_MACHINE\Software\Microsoft\Windows\CurrentVersion\RunOnce
HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Explorer\User Shell Folders
HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Explorer\Shell Folders
HKEY_LOCAL_MACHINE\SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\Shell Folders
HKEY_LOCAL_MACHINE\SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\User Shell Folders
HKEY_LOCAL_MACHINE\Software\Microsoft\Windows\CurrentVersion\RunServicesOnce
HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\RunServicesOnce
HKEY_LOCAL_MACHINE\Software\Microsoft\Windows\CurrentVersion\RunServices
HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\RunServices
HKEY_LOCAL_MACHINE\Software\Microsoft\Windows\CurrentVersion\Policies\Explorer\Run
HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Policies\Explorer\Run
HKEY_LOCAL_MACHINE\Software\Microsoft\Windows NT\CurrentVersion\Winlogon\Userinit
HKEY_LOCAL_MACHINE\Software\Microsoft\Windows NT\CurrentVersion\Winlogon\Shell
HKEY_CURRENT_USER\Software\Microsoft\Windows NT\CurrentVersion\Windows
HKEY_LOCAL_MACHINE\System\CurrentControlSet\Control\Session Manager
```
---

### **3. Allowed Tab**

**Purpose:**

Manage the list of startup items that are explicitly allowed. Items in this list will not trigger alerts or warnings.

**How to Use:**
- **Context Menu**
  - **Remove:** Remove items that are no longer trusted. Select item in the list view, click "Remove". Review the confirmation at the bottom of the window and select OK/Cancel as desired.
  - **Refresh:** Refreshes list. Unlikely to be required as changes are applied immediately, but, just in case!
  - **CopyPath:** Copies the full path of selected item.
  - **Information...:** Displays available read-only metadata about the item.
  - **Move to Denied:** Transfers selected entries to Denied without immediately deleting live Windows items. Normal monitoring and Denied settings then apply.
  - **Enable Task / Disable Task:** Changes the enabled state of concrete scheduled tasks; see Scheduled Task Management below.
- **Use Case:**  
  For trusted programs you know and want to keep running at startup.
- **Manual rule additions:**
  You can now add your own rules to both the allowed/Denied tabs, but please read this first: [Warning and instructions.](Allowed_Denied_Rules.md)

---

### **4. Denied Tab**

**Purpose:**

Manage the list of startup items that are explicitly denied. Any item matching entries in this list will trigger alerts and may be blocked.

**How to Use:**  
- **Context Menu**
  - **Remove:** Remove entries if a program is no longer considered a threat. Select item in the list view, click "Remove". Review the confirmation at the bottom of the window and select OK/Cancel as desired.
  - **Refresh:** Refreshes list. Unlikely to be required as changes are applied immediately, again, just in case!
  - **CopyPath:** Copies the full path of selected item.
  - **Information...:** Displays available read-only metadata. Previously removed objects may no longer be available.
  - **Move to Allowed:** Transfers selected entries to Allowed, but does not restore any previously deleted Windows objects.
- **Use Case:**  
  For known threats, unwanted software, or items you want to prevent from running at startup.
- **Manual rule additions:**
  You can now add your own rules to both the allowed/Denied tabs, but please read this first: [Warning and instructions.](Allowed_Denied_Rules.md)

---

### **5. Other Tabs**

Additional tabs for advanced settings, such as:
- **Base Startup / Base Tasks:** View and manage the persistent baselines of startup items and scheduled tasks.
  - **Use:** See which items were present during initial setup and adjust the baselines as needed.
  - **Move to Denied:** Transfers selected baseline entries to Denied.
  - **Information...:** Displays available read-only information about the selected item.
  - **Base Tasks** also provides **Enable Task** and **Disable Task**.
- **Log:**  View logging details, such as log file path and retention. Delete existing log to start afresh. You can select and right click to copy or use keyboard shortcuts.

---

## Scheduled Task Management

Open Settings and select **Base Tasks**, or select a concrete scheduled-task entry in **Allowed**.

- To change one task, right-click its unticked row and select **Enable Task** or **Disable Task**.
- To change multiple tasks, tick their checkboxes, then right-click any checked task and select the required command. Checked non-task entries and rules are ignored.
- Confirm the operation. A progress window and a results dialog show the outcome, and each attempted task operation is logged as `ENABLE_TASK` or `DISABLE_TASK`.
- The **Task state** column displays Enabled or Disabled. It reads Windows directly when entering either tab, choosing Refresh or completing an enable/disable operation. Unavailable means Windows did not return the task state; it does not mean Disabled. Non-task entries and rules have no task state.
- Use **Information...** to inspect the available task definition and runtime state.

Disabling a task leaves it registered in Windows and prevents future starts while disabled; it does not stop a task that is already running. Enabling restores its ability to run according to its existing triggers. These commands do not change task triggers, Allowed/Denied entries or baseline fingerprints. Denied rules still apply. Disabling system or application maintenance tasks can affect Windows or application functionality. Delay controls are not provided.

---

## **Managing Tabs Effectively**

- **Use Allowed and Denied Tabs** to fine-tune which startup items are permitted or blocked. For example if a review was accidentally accepted or denied, you can amend here.
- **Review Baseline** periodically to ensure only legitimate items are included.
- **Consult Log Tab** for troubleshooting or audit purposes.

---

## **Typical Usage Flow**

1. **Configure monitoring frequency and targets** in Main Settings.
2. **Review Locations Tab** — enable/disable or add/remove monitored areas.
3. **Populate Allowed Tab** with trusted items to reduce unnecessary alerts.
4. **Populate Denied Tab** with unwanted or suspicious items for proactive blocking.
5. **Check Baseline and Log Tabs** for additional control and troubleshooting.
6. **Save and exit** — settings take effect immediately.

---

## **Notes**

- Invalid values prompt warnings and revert to previous/default settings.
- All changes are saved automatically unless otherwise specified.
- Tip: To reduce repeat notification of items already denied but that continue to reoccur, uncheck the box for `Review denied items again`.

---

For further support or questions, contact me, preferably on the StartupMonitor forum at [PortableFreeware.com](https://www.portablefreeware.com/forums/viewtopic.php?t=26600&start=15).

---

## Building & Running

1. Requires [python-3.10.9-embed-amd64](https://www.python.org/downloads/windows/).
2. Extract Source files and open `build_SM64.bat`.
3. The build script defaults to the versioned portable Python folder `_Tools\Python\_3.10.9` beside the project folder. If necessary, change this line to point to the folder containing `python.exe`:
   `set "PYTHON_DIR=%TOOLS_DIR%\python\_3.10.9"`
4. Run `build_SM64.bat` to create the exe.

---

## License

MIT

---
