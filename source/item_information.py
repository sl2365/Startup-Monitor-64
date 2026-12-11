from __future__ import annotations

import json
import os
import re
import shutil
import subprocess
import xml.etree.ElementTree as ET
from datetime import datetime
from pathlib import Path
from typing import Any, Dict, Iterable, List, Optional, Tuple

try:
    import winreg
except ImportError:  # Allows syntax checking on non-Windows systems.
    winreg = None  # type: ignore

from engine import (
    RULE_FILE_NAME,
    RULE_REG_EXACT,
    RULE_REG_PREFIX,
    RULE_TASK_EXACT,
    RULE_TASK_PREFIX,
)


CREATE_NO_WINDOW = getattr(
    subprocess,
    "CREATE_NO_WINDOW",
    0,
)


def build_item_information(
    item_type: str,
    key: str,
    detail: str = "",
) -> Tuple[str, str]:
    normalised_type = item_type.strip().casefold()

    if normalised_type in ("reg", "registry"):
        title = "Registry Information"
        sections = _registry_information(key)
    elif normalised_type == "task":
        title = "Scheduled Task Information"
        sections = _task_information(key, detail)
    elif normalised_type == "folder":
        title = "Folder Information"
        sections = _file_information(key, folder_only=True)
    else:
        title = "File Information"
        sections = _file_information(key)

    return title, _render_sections(sections)


def _render_sections(
    sections: Iterable[Tuple[str, List[Tuple[str, str]]]],
) -> str:
    lines: List[str] = []

    for section_name, fields in sections:
        if lines:
            lines.append("")

        lines.append(f"[{section_name}]")

        if not fields:
            lines.append("Unavailable")
            continue

        for name, value in fields:
            text = value if value else "Unavailable"
            value_lines = text.splitlines() or ["Unavailable"]
            lines.append(f"{name}: {value_lines[0]}")

            for continuation in value_lines[1:]:
                lines.append(f"    {continuation}")

    return "\n".join(lines)


def _file_information(
    key: str,
    folder_only: bool = False,
) -> List[Tuple[str, List[Tuple[str, str]]]]:
    if key.startswith(RULE_FILE_NAME):
        filename = key[len(RULE_FILE_NAME):].strip()

        return [
            (
                "Rule",
                [
                    ("Rule type", "File name equals"),
                    ("Filename", filename),
                    (
                        "Specific file",
                        "Not applicable - this rule can match files in more than one monitored folder.",
                    ),
                ],
            )
        ]

    expanded = os.path.expandvars(key)
    path = Path(expanded)
    exists = path.exists()

    fields: List[Tuple[str, str]] = [
        ("Stored path", key),
    ]

    if expanded != key:
        fields.append(("Expanded path", expanded))

    fields.extend(
        [
            ("Exists", _yes_no(exists)),
            (
                "Type",
                "Folder"
                if path.is_dir()
                else _file_type_description(path),
            ),
        ]
    )

    if exists:
        try:
            stat = path.stat()
            fields.extend(
                [
                    (
                        "Size",
                        "Not applicable"
                        if path.is_dir()
                        else _format_size(stat.st_size),
                    ),
                    (
                        "Created",
                        _format_timestamp(stat.st_ctime),
                    ),
                    (
                        "Modified",
                        _format_timestamp(stat.st_mtime),
                    ),
                ]
            )
        except OSError as error:
            fields.append(("File metadata", f"Unavailable: {error}"))

    sections: List[
        Tuple[str, List[Tuple[str, str]]]
    ] = [("File" if not folder_only else "Folder", fields)]

    if (
        not folder_only
        and exists
        and path.is_file()
        and path.suffix.casefold() == ".lnk"
    ):
        shortcut = _shortcut_information(path)
        sections.append(("Shortcut", shortcut))

        target = _field_value(shortcut, "Target")

        if target:
            target_path = _resolve_existing_path(target)

            if target_path is not None:
                sections.extend(
                    _binary_information_sections(
                        target_path,
                        "Shortcut Target",
                    )
                )

    elif (
        not folder_only
        and exists
        and path.is_file()
        and _is_binary_candidate(path)
    ):
        sections.extend(
            _binary_information_sections(
                path,
                "Executable / Component",
            )
        )

    return sections


def _registry_information(
    key: str,
) -> List[Tuple[str, List[Tuple[str, str]]]]:
    if key.startswith(RULE_REG_PREFIX):
        rule = key[len(RULE_REG_PREFIX):].strip()

        if "|" not in rule:
            return [
                (
                    "Rule",
                    [
                        ("Rule type", "Registry value name starts with"),
                        ("Rule", rule),
                    ],
                )
            ]

        path, prefix = rule.rsplit("|", 1)
        fields = [
            ("Rule type", "Registry value name starts with"),
            ("Registry key", path),
            ("Value-name prefix", prefix),
        ]
        matches = _matching_registry_values(path, prefix)
        fields.append(
            (
                "Current matching values",
                "\n".join(matches)
                if matches
                else "None found",
            )
        )

        return [("Rule", fields)]

    rule_type = ""
    registry_key = key

    if key.startswith(RULE_REG_EXACT):
        rule_type = "Registry value equals"
        registry_key = key[len(RULE_REG_EXACT):].strip()

    sections: List[
        Tuple[str, List[Tuple[str, str]]]
    ] = []

    if rule_type:
        sections.append(
            (
                "Rule",
                [
                    ("Rule type", rule_type),
                    ("Registry item", registry_key),
                ],
            )
        )

    record = _read_registry_value(registry_key)

    registry_fields: List[Tuple[str, str]] = [
        ("Stored item", registry_key),
        ("Exists", _yes_no(record is not None)),
    ]

    if "|" in registry_key:
        path, value_name = registry_key.rsplit("|", 1)
        registry_fields.extend(
            [
                ("Registry key", path),
                (
                    "Value name",
                    value_name if value_name else "(Default)",
                ),
            ]
        )

    if record is not None:
        data, kind, view_name = record
        data_text = _registry_data_text(data)
        registry_fields.extend(
            [
                ("Registry view", view_name),
                ("Value type", _registry_type_name(kind)),
                ("Data", data_text),
            ]
        )

        if isinstance(data, str):
            expanded = os.path.expandvars(data)

            if expanded != data:
                registry_fields.append(
                    ("Expanded data", expanded)
                )

            command_path = _resolve_command_path(expanded)

            if command_path is not None:
                registry_fields.append(
                    ("Resolved executable", str(command_path))
                )

    sections.append(("Registry Value", registry_fields))

    if record is not None and isinstance(record[0], str):
        command_path = _resolve_command_path(
            os.path.expandvars(record[0])
        )

        if command_path is not None:
            sections.extend(
                _binary_information_sections(
                    command_path,
                    "Referenced Executable",
                )
            )

    return sections


def _task_information(
    key: str,
    detail: str,
) -> List[Tuple[str, List[Tuple[str, str]]]]:
    if key.startswith(RULE_TASK_PREFIX):
        prefix = key[len(RULE_TASK_PREFIX):].strip()

        return [
            (
                "Rule",
                [
                    ("Rule type", "Scheduled task name starts with"),
                    ("Task-name prefix", prefix),
                    (
                        "Specific task",
                        "Not applicable - this rule can match more than one task.",
                    ),
                ],
            )
        ]

    rule_type = ""
    task_name = key

    if key.startswith(RULE_TASK_EXACT):
        rule_type = "Scheduled task name equals"
        task_name = key[len(RULE_TASK_EXACT):].strip()

    sections: List[
        Tuple[str, List[Tuple[str, str]]]
    ] = []

    if rule_type:
        sections.append(
            (
                "Rule",
                [
                    ("Rule type", rule_type),
                    ("Task", task_name),
                ],
            )
        )

    xml_root = _task_xml(task_name)
    runtime = _task_runtime_information(task_name)

    task_fields: List[Tuple[str, str]] = [
        ("Task path", task_name),
        (
            "Exists",
            _yes_no(
                xml_root is not None
                or bool(runtime)
            ),
        ),
    ]

    if detail:
        task_fields.append(("Detected command", detail))

    if runtime:
        for field_name in (
            "State",
            "Last run time",
            "Next run time",
            "Last task result",
            "Missed runs",
        ):
            value = runtime.get(field_name)

            if value not in (None, ""):
                task_fields.append(
                    (field_name, str(value))
                )

    sections.append(("Task", task_fields))

    if xml_root is None:
        return sections

    registration = _find_child(xml_root, "RegistrationInfo")

    if registration is not None:
        fields = _selected_xml_fields(
            registration,
            (
                "Author",
                "Description",
                "URI",
                "Date",
                "Source",
                "Version",
            ),
        )

        if fields:
            sections.append(("Registration", fields))

    principals = _find_child(xml_root, "Principals")

    if principals is not None:
        fields: List[Tuple[str, str]] = []

        for principal_number, principal in enumerate(
            list(principals),
            start=1,
        ):
            prefix = (
                ""
                if len(list(principals)) == 1
                else f"Principal {principal_number} "
            )

            for name in (
                "UserId",
                "GroupId",
                "LogonType",
                "RunLevel",
                "DisplayName",
            ):
                value = _child_text(principal, name)

                if value:
                    fields.append((f"{prefix}{name}", value))

        if fields:
            sections.append(("Security", fields))

    settings = _find_child(xml_root, "Settings")

    if settings is not None:
        fields = _selected_xml_fields(
            settings,
            (
                "Enabled",
                "Hidden",
                "RunOnlyIfIdle",
                "WakeToRun",
                "ExecutionTimeLimit",
                "MultipleInstancesPolicy",
                "DisallowStartIfOnBatteries",
                "StopIfGoingOnBatteries",
            ),
        )

        if fields:
            sections.append(("Settings", fields))

    triggers = _find_child(xml_root, "Triggers")

    if triggers is not None:
        trigger_fields: List[Tuple[str, str]] = []

        for number, trigger in enumerate(list(triggers), start=1):
            summary = _xml_leaf_summary(trigger)
            trigger_fields.append(
                (
                    f"Trigger {number}",
                    _local_name(trigger.tag)
                    + (f"\n{summary}" if summary else ""),
                )
            )

        if trigger_fields:
            sections.append(("Triggers", trigger_fields))

    actions = _find_child(xml_root, "Actions")

    if actions is not None:
        action_fields: List[Tuple[str, str]] = []
        referenced_components: List[
            Tuple[str, Path]
        ] = []

        for number, action in enumerate(list(actions), start=1):
            action_type = _local_name(action.tag)
            details: List[str] = [action_type]

            if action_type == "Exec":
                command = _child_text(action, "Command")
                arguments = _child_text(action, "Arguments")
                working_directory = _child_text(
                    action,
                    "WorkingDirectory",
                )

                if command:
                    details.append(f"Command: {command}")

                if arguments:
                    details.append(f"Arguments: {arguments}")

                if working_directory:
                    details.append(
                        f"Working directory: {working_directory}"
                    )

                resolved = _resolve_command_path(
                    os.path.expandvars(command)
                )

                if resolved is not None:
                    details.append(
                        f"Resolved executable: {resolved}"
                    )
                    referenced_components.append(
                        (f"Action {number} Executable", resolved)
                    )

            elif action_type == "ComHandler":
                class_id = _child_text(action, "ClassId")
                data = _child_text(action, "Data")

                if class_id:
                    details.append(f"Class ID: {class_id}")
                    component = _resolve_com_handler(class_id)

                    if component is not None:
                        details.append(
                            f"Resolved component: {component}"
                        )
                        referenced_components.append(
                            (f"Action {number} COM Component", component)
                        )

                if data:
                    details.append(f"Data: {data}")

            else:
                summary = _xml_leaf_summary(action)

                if summary:
                    details.append(summary)

            action_fields.append(
                (
                    f"Action {number}",
                    "\n".join(details),
                )
            )

        if action_fields:
            sections.append(("Actions", action_fields))

        seen_components = set()

        for section_name, component in referenced_components:
            normalised = str(component).casefold()

            if normalised in seen_components:
                continue

            seen_components.add(normalised)
            sections.extend(
                _binary_information_sections(
                    component,
                    section_name,
                )
            )

    return sections


def _task_xml(task_name: str) -> Optional[ET.Element]:
    clean_name = task_name.strip().rstrip("\\")

    if os.name != "nt" or not clean_name:
        return None

    if "\\" in clean_name:
        task_folder, leaf_name = clean_name.rsplit("\\", 1)
        task_folder = task_folder or "\\"
    else:
        task_folder = "\\"
        leaf_name = clean_name

    # RegisteredTask.Xml is the Task Scheduler service's own XML
    # representation of the registered task. Use that first because
    # some Windows tasks do not export reliably through the
    # ScheduledTasks PowerShell cmdlets.
    script = f"""
$ErrorActionPreference = 'Stop'
$service = New-Object -ComObject 'Schedule.Service'
$service.Connect()
$folder = $service.GetFolder({_ps_quote(task_folder)})
$registeredTask = $folder.GetTask({_ps_quote(leaf_name)})
[pscustomobject]@{{
    Xml = [string]$registeredTask.Xml
}} | ConvertTo-Json -Compress
"""

    data = _run_powershell_json(
        script,
        timeout=20,
    )

    xml_text = ""

    if isinstance(data, dict):
        xml_text = str(
            data.get("Xml", "")
            or ""
        ).strip()

    # Fallback for systems where the Task Scheduler COM automation
    # interface is unavailable for a particular task.
    if not xml_text:
        export_path = (
            "\\"
            if task_folder == "\\"
            else task_folder.rstrip("\\") + "\\"
        )

        fallback_script = f"""
$ErrorActionPreference = 'Stop'
$xml = Export-ScheduledTask -TaskName {_ps_quote(leaf_name)} -TaskPath {_ps_quote(export_path)}
[pscustomobject]@{{
    Xml = [string]$xml
}} | ConvertTo-Json -Compress
"""

        fallback_data = _run_powershell_json(
            fallback_script,
            timeout=30,
        )

        if isinstance(fallback_data, dict):
            xml_text = str(
                fallback_data.get("Xml", "")
                or ""
            ).strip()

    if not xml_text:
        return None

    try:
        return ET.fromstring(xml_text)
    except ET.ParseError:
        return None


def _task_runtime_information(
    task_name: str,
) -> Dict[str, Any]:
    clean_name = task_name.strip().rstrip("\\")

    if not clean_name:
        return {}

    if "\\" in clean_name:
        task_path, leaf_name = clean_name.rsplit("\\", 1)
        task_path = (task_path or "") + "\\"
    else:
        task_path = "\\"
        leaf_name = clean_name

    script = f"""
$ErrorActionPreference = 'Stop'
$task = Get-ScheduledTask -TaskName {_ps_quote(leaf_name)} -TaskPath {_ps_quote(task_path)}
$info = $task | Get-ScheduledTaskInfo
$result = [uint32]$info.LastTaskResult
$hasRun = ($result -ne 0x00041303)
[pscustomobject]@{{
    State = [string]$task.State
    LastRunTime = if ($hasRun -and $info.LastRunTime -and $info.LastRunTime.Year -ge 2000) {{ $info.LastRunTime.ToString('yyyy-MM-dd HH:mm:ss') }} else {{ '' }}
    NextRunTime = if ($info.NextRunTime -and $info.NextRunTime.Year -ge 2000) {{ $info.NextRunTime.ToString('yyyy-MM-dd HH:mm:ss') }} else {{ '' }}
    LastTaskResult = [string]$result
    NumberOfMissedRuns = [string]$info.NumberOfMissedRuns
}} | ConvertTo-Json -Compress
"""

    data = _run_powershell_json(script, timeout=20)

    if not isinstance(data, dict):
        return {}

    raw_result = str(data.get("LastTaskResult", "") or "")
    result_text = raw_result

    try:
        result_code = int(raw_result)
    except (TypeError, ValueError):
        result_code = None

    if result_code is not None:
        result_names = {
            0x00041300: "Task is ready to run",
            0x00041301: "Task is currently running",
            0x00041302: "Task is disabled",
            0x00041303: "Task has not yet run",
            0x00041304: "No more runs are scheduled",
            0x00041305: "Task is not scheduled",
            0x00041306: "Last run was terminated",
            0x00041307: "Task has no valid triggers",
        }
        description = result_names.get(result_code, "")
        result_text = f"0x{result_code:08X}"

        if description:
            result_text += f" - {description}"

    return {
        "State": data.get("State", ""),
        "Last run time": data.get("LastRunTime", "") or (
            "Never"
            if result_code == 0x00041303
            else ""
        ),
        "Next run time": data.get("NextRunTime", ""),
        "Last task result": result_text,
        "Missed runs": data.get("NumberOfMissedRuns", ""),
    }


def _shortcut_information(
    path: Path,
) -> List[Tuple[str, str]]:
    script = f"""
$ErrorActionPreference = 'Stop'
$shell = New-Object -ComObject WScript.Shell
$link = $shell.CreateShortcut({_ps_quote(str(path))})
[pscustomobject]@{{
    TargetPath = [string]$link.TargetPath
    Arguments = [string]$link.Arguments
    WorkingDirectory = [string]$link.WorkingDirectory
    Description = [string]$link.Description
    IconLocation = [string]$link.IconLocation
}} | ConvertTo-Json -Compress
"""

    data = _run_powershell_json(script, timeout=15)

    if not isinstance(data, dict):
        return [("Shortcut details", "Unavailable")]

    fields: List[Tuple[str, str]] = []

    for label, key in (
        ("Target", "TargetPath"),
        ("Arguments", "Arguments"),
        ("Working directory", "WorkingDirectory"),
        ("Description", "Description"),
        ("Icon", "IconLocation"),
    ):
        value = str(data.get(key, "") or "")

        if value:
            fields.append((label, value))

    return fields or [("Shortcut details", "Unavailable")]


def _binary_information_sections(
    path: Path,
    section_name: str,
) -> List[Tuple[str, List[Tuple[str, str]]]]:
    fields: List[Tuple[str, str]] = [
        ("Path", str(path)),
        ("Exists", _yes_no(path.exists())),
    ]

    if not path.exists() or not path.is_file():
        return [(section_name, fields)]

    data = _file_version_and_signature(path)

    if data:
        for label, key in (
            ("Description", "FileDescription"),
            ("Product", "ProductName"),
            ("Company / Publisher", "CompanyName"),
            ("File version", "FileVersion"),
            ("Product version", "ProductVersion"),
            ("Signature status", "SignatureStatus"),
            ("Signer", "Signer"),
        ):
            value = str(data.get(key, "") or "")

            if value:
                fields.append((label, value))
    else:
        fields.append(
            (
                "Version / signature metadata",
                "Unavailable",
            )
        )

    return [(section_name, fields)]


def _file_version_and_signature(
    path: Path,
) -> Dict[str, Any]:
    script = f"""
$ErrorActionPreference = 'Stop'
$item = Get-Item -LiteralPath {_ps_quote(str(path))}
$version = $item.VersionInfo
$signature = Get-AuthenticodeSignature -LiteralPath {_ps_quote(str(path))}
[pscustomobject]@{{
    FileDescription = [string]$version.FileDescription
    ProductName = [string]$version.ProductName
    CompanyName = [string]$version.CompanyName
    FileVersion = [string]$version.FileVersion
    ProductVersion = [string]$version.ProductVersion
    SignatureStatus = [string]$signature.Status
    Signer = if ($signature.SignerCertificate) {{ [string]$signature.SignerCertificate.Subject }} else {{ '' }}
}} | ConvertTo-Json -Compress
"""

    data = _run_powershell_json(script, timeout=20)

    return data if isinstance(data, dict) else {}


def _run_powershell_json(
    script: str,
    timeout: int,
) -> Any:
    if os.name != "nt":
        return None

    powershell = shutil.which("powershell.exe")

    if powershell is None:
        return None

    try:
        completed = subprocess.run(
            [
                powershell,
                "-NoProfile",
                "-NonInteractive",
                "-ExecutionPolicy",
                "Bypass",
                "-Command",
                script,
            ],
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            creationflags=CREATE_NO_WINDOW,
            timeout=timeout,
            check=False,
        )
    except (OSError, subprocess.TimeoutExpired):
        return None

    if completed.returncode != 0:
        return None

    output = completed.stdout.strip()

    if not output:
        return None

    try:
        return json.loads(output)
    except json.JSONDecodeError:
        return None


def _ps_quote(value: str) -> str:
    return "'" + value.replace("'", "''") + "'"


def _read_registry_value(
    key_spec: str,
) -> Optional[Tuple[Any, int, str]]:
    if winreg is None or "|" not in key_spec:
        return None

    path, value_name = key_spec.rsplit("|", 1)
    parsed = _parse_registry_path(path)

    if parsed is None:
        return None

    hive, subkey = parsed

    for view_flag, view_name in _registry_views():
        try:
            with winreg.OpenKey(
                hive,
                subkey,
                0,
                winreg.KEY_READ | view_flag,
            ) as handle:
                data, kind = winreg.QueryValueEx(
                    handle,
                    value_name,
                )

            return data, kind, view_name
        except (
            FileNotFoundError,
            PermissionError,
            OSError,
        ):
            continue

    return None


def _matching_registry_values(
    path: str,
    prefix: str,
) -> List[str]:
    if winreg is None:
        return []

    parsed = _parse_registry_path(path)

    if parsed is None:
        return []

    hive, subkey = parsed
    matches: List[str] = []
    seen = set()

    for view_flag, view_name in _registry_views():
        try:
            with winreg.OpenKey(
                hive,
                subkey,
                0,
                winreg.KEY_READ | view_flag,
            ) as handle:
                index = 0

                while True:
                    try:
                        value_name, _data, _kind = winreg.EnumValue(
                            handle,
                            index,
                        )
                    except OSError:
                        break

                    index += 1

                    if not value_name.casefold().startswith(
                        prefix.casefold()
                    ):
                        continue

                    identity = value_name.casefold()

                    if identity in seen:
                        continue

                    seen.add(identity)
                    matches.append(
                        f"{value_name} ({view_name})"
                    )

                    if len(matches) >= 20:
                        matches.append("Additional matches omitted")
                        return matches
        except (
            FileNotFoundError,
            PermissionError,
            OSError,
        ):
            continue

    return matches


def _parse_registry_path(
    path: str,
) -> Optional[Tuple[Any, str]]:
    if winreg is None:
        return None

    cleaned = path.strip().rstrip("\\")

    if cleaned.casefold().startswith("computer\\"):
        cleaned = cleaned[9:]

    prefixes = (
        ("HKEY_CURRENT_USER\\", winreg.HKEY_CURRENT_USER),
        ("HKEY_LOCAL_MACHINE\\", winreg.HKEY_LOCAL_MACHINE),
        ("HKEY_CLASSES_ROOT\\", winreg.HKEY_CLASSES_ROOT),
        ("HKCU\\", winreg.HKEY_CURRENT_USER),
        ("HKLM\\", winreg.HKEY_LOCAL_MACHINE),
        ("HKCR\\", winreg.HKEY_CLASSES_ROOT),
    )

    upper = cleaned.upper()

    for prefix, hive in prefixes:
        if upper.startswith(prefix):
            return hive, cleaned[len(prefix):]

    return None


def _registry_views() -> Iterable[Tuple[int, str]]:
    if winreg is None:
        return []

    return (
        (winreg.KEY_WOW64_64KEY, "64-bit"),
        (winreg.KEY_WOW64_32KEY, "32-bit"),
    )


def _resolve_com_handler(
    class_id: str,
) -> Optional[Path]:
    if winreg is None:
        return None

    class_id = class_id.strip()

    if not class_id:
        return None

    for server_key in (
        "InprocServer32",
        "LocalServer32",
    ):
        subkey = f"CLSID\\{class_id}\\{server_key}"

        for view_flag, _view_name in _registry_views():
            try:
                with winreg.OpenKey(
                    winreg.HKEY_CLASSES_ROOT,
                    subkey,
                    0,
                    winreg.KEY_READ | view_flag,
                ) as handle:
                    data, _kind = winreg.QueryValueEx(handle, "")
            except (
                FileNotFoundError,
                PermissionError,
                OSError,
            ):
                continue

            if isinstance(data, str):
                resolved = _resolve_command_path(
                    os.path.expandvars(data)
                )

                if resolved is not None:
                    return resolved

    return None


def _resolve_command_path(
    command: str,
) -> Optional[Path]:
    text = command.strip()

    if not text:
        return None

    candidate = ""

    if text.startswith('"'):
        closing = text.find('"', 1)

        if closing > 1:
            candidate = text[1:closing]
    else:
        executable_match = re.match(
            r"(?i)^(.+?\.(?:exe|com|bat|cmd|ps1|dll))(?=\s|,|$)",
            text,
        )

        if executable_match:
            candidate = executable_match.group(1)
        else:
            candidate = text.split(None, 1)[0]

    candidate = candidate.strip().strip('"')

    if not candidate:
        return None

    expanded = os.path.expandvars(candidate)
    path = Path(expanded)

    if path.exists():
        return path

    located = shutil.which(expanded)

    if located:
        return Path(located)

    return None


def _resolve_existing_path(
    value: str,
) -> Optional[Path]:
    expanded = os.path.expandvars(value.strip().strip('"'))

    if not expanded:
        return None

    path = Path(expanded)

    if path.exists():
        return path

    located = shutil.which(expanded)

    return Path(located) if located else None


def _registry_type_name(kind: int) -> str:
    if winreg is None:
        return str(kind)

    names = {
        winreg.REG_NONE: "REG_NONE",
        winreg.REG_SZ: "REG_SZ",
        winreg.REG_EXPAND_SZ: "REG_EXPAND_SZ",
        winreg.REG_BINARY: "REG_BINARY",
        winreg.REG_DWORD: "REG_DWORD",
        winreg.REG_MULTI_SZ: "REG_MULTI_SZ",
        winreg.REG_QWORD: "REG_QWORD",
    }

    return names.get(kind, f"Type {kind}")


def _registry_data_text(data: Any) -> str:
    if isinstance(data, bytes):
        hex_text = data.hex(" ").upper()

        if len(hex_text) > 512:
            return hex_text[:512] + " ..."

        return hex_text

    if isinstance(data, (list, tuple)):
        return "\n".join(str(value) for value in data)

    return str(data)


def _selected_xml_fields(
    parent: ET.Element,
    names: Iterable[str],
) -> List[Tuple[str, str]]:
    fields: List[Tuple[str, str]] = []

    for name in names:
        value = _child_text(parent, name)

        if value:
            fields.append((name, value))

    return fields


def _xml_leaf_summary(element: ET.Element) -> str:
    lines: List[str] = []

    def walk(current: ET.Element, prefix: str = "") -> None:
        children = list(current)

        if not children:
            value = (current.text or "").strip()

            if value:
                name = prefix + _local_name(current.tag)
                lines.append(f"{name}: {value}")

            return

        current_name = _local_name(current.tag)
        next_prefix = (
            prefix + current_name + "."
            if current_name not in (
                "Triggers",
                "Actions",
            )
            else prefix
        )

        for child in children:
            walk(child, next_prefix)

    for child in list(element):
        walk(child)

    if len(lines) > 30:
        lines = lines[:30] + ["Additional details omitted"]

    return "\n".join(lines)


def _find_child(
    parent: ET.Element,
    local_name: str,
) -> Optional[ET.Element]:
    for child in list(parent):
        if _local_name(child.tag) == local_name:
            return child

    return None


def _child_text(
    parent: ET.Element,
    local_name: str,
) -> str:
    child = _find_child(parent, local_name)

    if child is None:
        return ""

    return (child.text or "").strip()


def _local_name(tag: str) -> str:
    return tag.rsplit("}", 1)[-1]


def _field_value(
    fields: Iterable[Tuple[str, str]],
    name: str,
) -> str:
    for field_name, value in fields:
        if field_name == name:
            return value

    return ""


def _file_type_description(path: Path) -> str:
    if path.is_dir():
        return "Folder"

    suffix = path.suffix

    if not suffix:
        return "File"

    if suffix.casefold() == ".lnk":
        return "Windows shortcut (.lnk)"

    return f"{suffix} file"


def _is_binary_candidate(path: Path) -> bool:
    return path.suffix.casefold() in {
        ".exe",
        ".dll",
        ".sys",
        ".ocx",
        ".cpl",
        ".scr",
        ".com",
        ".ps1",
        ".psm1",
    }


def _format_size(size: int) -> str:
    if size < 1024:
        return f"{size} bytes"

    units = ("KB", "MB", "GB", "TB")
    value = float(size)

    for unit in units:
        value /= 1024.0

        if value < 1024.0 or unit == units[-1]:
            return f"{value:.2f} {unit} ({size:,} bytes)"

    return f"{size:,} bytes"


def _format_timestamp(timestamp: float) -> str:
    try:
        return datetime.fromtimestamp(timestamp).strftime(
            "%Y-%m-%d %H:%M:%S"
        )
    except (OSError, OverflowError, ValueError):
        return "Unavailable"


def _yes_no(value: bool) -> str:
    return "Yes" if value else "No"
