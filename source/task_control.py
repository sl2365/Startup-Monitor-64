"""Change the enabled state of one concrete, registered Windows task."""
from __future__ import annotations

import ctypes
import json
import os
import subprocess
from typing import List, Sequence, Tuple


def is_task_path(path: str) -> bool:
    """Accept an exact local Task Scheduler path, never a rule or wildcard."""
    if not path.startswith("\\") or any(
        char in '\"<>:/*?|\x00' or ord(char) < 32 for char in path
    ):
        return False
    parts = path[1:].split("\\")
    return all(part.strip() and part not in (".", "..") for part in parts)


def task_action_targets(
    rows: Sequence[Tuple[str, str, bool]],
    clicked_row: int,
) -> Tuple[List[str], int]:
    """Checked target: all checked concrete tasks. Otherwise: clicked task."""
    if not 0 <= clicked_row < len(rows):
        return [], 0
    kind, path, checked = rows[clicked_row]
    if kind.casefold() != "task" or not is_task_path(path):
        return [], 0

    candidates = [row for row in rows if row[2]] if checked else [rows[clicked_row]]
    targets: List[str] = []
    seen = set()
    ignored = 0
    for kind, path, _ in candidates:
        if kind.casefold() != "task" or not is_task_path(path):
            ignored += 1
            continue
        folded = path.casefold()
        if folded not in seen:
            targets.append(path)
            seen.add(folded)
    return targets, ignored


def _system_directory() -> str:
    # Resolve the Windows system directory through Windows itself, not PATH.
    if os.name != "nt":
        raise OSError("Task control requires Windows.")
    buffer = ctypes.create_unicode_buffer(32768)
    length = ctypes.windll.kernel32.GetSystemDirectoryW(buffer, len(buffer))
    if not 0 < length < len(buffer):
        raise OSError("Could not locate the Windows system directory.")
    return buffer.value


def _schtasks_executable() -> str:
    return os.path.join(_system_directory(), "schtasks.exe")


def _error_text(data: bytes) -> str:
    if data.startswith((b"\xff\xfe", b"\xfe\xff")):
        decoded = data.decode("utf-16", errors="replace")
    elif len(data) >= 4 and data[1:4:2] == b"\x00\x00":
        decoded = data.decode("utf-16-le", errors="replace")
    else:
        try:
            decoded = data.decode("utf-8-sig")
        except UnicodeDecodeError:
            try:
                decoded = data.decode("oem", errors="replace")
            except LookupError:
                decoded = data.decode("utf-8", errors="replace")
    return " ".join(decoded.split())[:500].replace(" | ", " / ")


def set_task_enabled(task_path: str, enabled: bool) -> Tuple[bool, str]:
    """Use Windows' native change operation; never create, delete or run tasks."""
    if not is_task_path(task_path):
        return False, "Not an exact local scheduled-task path."
    try:
        result = subprocess.run(
            [
                _schtasks_executable(),
                "/change",
                "/tn",
                task_path,
                "/enable" if enabled else "/disable",
            ],
            stdin=subprocess.DEVNULL,
            capture_output=True,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
            timeout=20,
            check=False,
        )
    except subprocess.TimeoutExpired:
        return False, "Windows did not respond within 20 seconds. State not confirmed."
    except OSError as error:
        return False, f"Could not change task: {error}"

    if result.returncode == 0:
        return True, "Task enabled." if enabled else "Task disabled."

    detail = _error_text(result.stderr) or _error_text(result.stdout)
    message = f"Windows returned exit code {result.returncode}."
    if detail:
        message += f" {detail}"
    return False, message


# Query all registered tasks in one read-only call. A task's enabled flag is
# independent of its transient Ready/Running state, and is not localised text.
_TASK_STATES_SCRIPT = r"""
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = New-Object System.Text.UTF8Encoding($false)
$rows = @(Get-ScheduledTask | ForEach-Object {
    if ($_.Settings.Enabled -is [bool]) {
        [pscustomobject]@{
            Path = [string]$_.TaskPath + [string]$_.TaskName
            Enabled = $_.Settings.Enabled
        }
    }
})
ConvertTo-Json -InputObject $rows -Compress
"""


def _parse_task_states(data: bytes) -> dict[str, bool]:
    rows = json.loads(data.decode("utf-8-sig"))
    if not isinstance(rows, list):
        raise ValueError("Expected a JSON array of registered tasks.")
    states: dict[str, bool] = {}
    conflicts = set()
    for row in rows:
        if not isinstance(row, dict):
            continue
        path = row.get("Path")
        enabled = row.get("Enabled")
        if not isinstance(path, str) or not is_task_path(path) or type(enabled) is not bool:
            continue
        key = path.casefold()
        if key in states and states[key] != enabled:
            conflicts.add(key)
        states[key] = enabled
    for key in conflicts:
        states.pop(key, None)
    return states


def read_task_states() -> tuple[dict[str, bool], str]:
    """Return an enabled-state snapshot, or an empty snapshot and error."""
    try:
        powershell = os.path.join(
            _system_directory(), "WindowsPowerShell", "v1.0", "powershell.exe"
        )
        result = subprocess.run(
            [powershell, "-NoProfile", "-NonInteractive", "-Command", _TASK_STATES_SCRIPT],
            stdin=subprocess.DEVNULL,
            capture_output=True,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
            timeout=30,
            check=False,
        )
        if result.returncode != 0:
            detail = _error_text(result.stderr) or _error_text(result.stdout)
            return {}, f"Windows task state query failed (exit {result.returncode}). {detail}".strip()
        return _parse_task_states(result.stdout), ""
    except subprocess.TimeoutExpired:
        return {}, "Windows did not return task states within 30 seconds."
    except (OSError, ValueError, UnicodeError) as error:
        return {}, f"Task state unavailable: {error}"


def task_state_label(path: str, states: dict[str, bool], fallback: str) -> str:
    if not is_task_path(path):
        return ""
    enabled = states.get(path.casefold())
    return ("Enabled" if enabled else "Disabled") if enabled is not None else fallback
