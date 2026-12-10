# Raw Claude Code transcripts

One folder per team member. Each `.jsonl` file is a Claude Code session transcript exactly as Claude Code wrote it
(one JSON object per line: prompts, Claude's replies, tool calls and tool output), with one change described below.

| File | Who | Session | Covers |
|---|---|---|---|
| `maeve/1402ab14-2a4e-4e7c-8000-282cf26d1bf0.jsonl` | Maeve | `1402ab14` | 2026-10-28 to 2026-12-09 |
| `tiffany/fb8100ef-eb43-46d5-bc0a-c4f0099c3a28.jsonl` | Tiffany | `fb8100ef` | 2026-11-05 |
| `tiffany/583048a7-55d1-4e8b-b4bf-ac5d6ccc59e7.jsonl` | Tiffany | `583048a7` | 2026-11-05 to 2026-12-06 |
| `tiffany/5d9a906a-3b3c-47d6-af18-53b60b2140a3.jsonl` | Tiffany | `5d9a906a` | 2026-12-06 to 2026-12-09 |
| `tiffany/b4206b35-ef66-470f-b132-67fb6ccf4d64.jsonl` | Tiffany | `b4206b35` | 2026-12-06 to 2026-12-10 (copied while the session was still open; it ends at the copy) |

**The one change: email address removed.** The repository is public, and the app records the account's email
address in its session context. In both people's files every occurrence of that address (and its user-name part) was
replaced with `[email removed]`; nothing else was changed, added or removed. Each file has the same number of lines
as the original and every line is still valid JSON. Maeve's was copied 2026-12-09 from
`%USERPROFILE%\.claude\projects\C--CS370-term-project\`; Tiffany's were copied 2026-12-10 from
`%USERPROFILE%\.claude\projects\C--Users-Tiffy-OneDrive-school-cs370-term-project-term-project\` (the main
session files only, as for Maeve). Both with:

```bash
sed 's/<address>/[email removed]/g; s/<user name part>/[email removed]/g' ORIGINAL.jsonl > <name>/<session>.jsonl
```

The originals are kept outside the repository and can be shown on request.

**What is in it.** Pasted Pi output (logs, test results), file contents Claude read, and the commands it ran on the
development PC. No camera frames: the project never writes frames anywhere, and only numbers derived from them
(marker counts, CVA, confidence) appear in logs. Searched before committing: no passwords, keys or access tokens.

**Line references.** `PROMPTLOG_MAEVE.md` cites messages as `L<n>`, the line number in Maeve's file.
`PROMPTLOG-tiffany.md` cites Tiffany's by session and line (for example `583048a7:339`); line numbers are the same
as in the originals.
