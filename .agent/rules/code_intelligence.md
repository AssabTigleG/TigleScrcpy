# Code Intelligence Rules

1. Use `edit_file` and `write_file` for all source edits; never use terminal replacement scripts (`sed`, `python -c`, PowerShell `-replace`).
2. Locate target symbols via `Select-String` before reading targeted line ranges in `read_file`; avoid repeated full-file reads.
3. Keep refactoring local to the requested feature and verify every edit with `.\build.bat` and runtime checks.
