# Raw Claude Code transcripts

One folder per team member. Each `.jsonl` file is a Claude Code session transcript exactly as Claude Code wrote it
(one JSON object per line: prompts, Claude's replies, tool calls and tool output), with one change described below.

| File | Who | Session | Covers |
|---|---|---|---|
| `maeve/1402ab14-2a4e-4e7c-8000-282cf26d1bf0.jsonl` | Maeve | `1402ab14` | 2026-10-28 to 2026-12-09 |
| `tiffany/` | Tiffany | (to add) | |

**The one change: email address removed.** The repository is public, and the app records the account's email
address in its session context. In Maeve's file every occurrence of that address (and its user-name part) was
replaced with `[email removed]`; nothing else was changed, added or removed. The file has the same number of lines
as the original and every line is still valid JSON. Copied 2026-12-09 from
`%USERPROFILE%\.claude\projects\C--CS370-term-project\`, with:

```bash
sed 's/<address>/[email removed]/g; s/<user name part>/[email removed]/g' ORIGINAL.jsonl > maeve/1402ab14-...jsonl
```

The original is kept outside the repository and can be shown on request.

**What is in it.** Pasted Pi output (logs, test results), file contents Claude read, and the commands it ran on the
development PC. No camera frames: the project never writes frames anywhere, and only numbers derived from them
(marker counts, CVA, confidence) appear in logs. Searched before committing: no passwords, keys or access tokens.

**Line references.** `PROMPTLOG_MAEVE.md` cites messages as `L<n>`, the line number in Maeve's file.
