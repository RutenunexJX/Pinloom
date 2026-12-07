# Paired SumatraPDF maintenance

Pinloom 0.4.30 ships the SumatraPDF 3.6.1 `pinloom.2` reader with the
`deskgrid.pinloom/v1` integration. `integrations/sumatra/source.json` records
the upstream and customized base revisions, base patch, final executable hash
and complete source archive hash. The original PDF preview runtime uses the
customized base revision.
The standalone reader source remains on `codex/pinloom-native-capture` in the independent SumatraPDF checkout.
The Pinloom repository stores the customization patch and build inputs. Each
published release's `reader/source/SumatraPDF-source.zip` contains the
corresponding reader source and vendored dependencies. The 0.4.23 archive
includes the DeskGrid changes and their generated Visual Studio projects.
The 0.4.26 source archive includes the profile checks. The package also supplies
`reader-profile.patch` for earlier source archives. The 0.4.27 source archive includes
the `reader-search.patch` overlay, which updates
the Find box when forwarding a search and reports completed text matches through `search-state`.
Standalone Pinloom sends `pinloom-reader/v2` with its reader profile on each capability,
selection, page-state and search-state request. An empty
profile selects a reader launched with its default application data directory.
The reader checks its own profile before handling the request. DeskGrid's
in-process `pinloom-reader/v1` contract continues to use its private node session.
Do not push Pinloom customizations to the official SumatraPDF upstream remote.

## Operation

Open `reader/SumatraPDF.exe`, click Capture, drag a rectangle within one page,
and save from the adjacent card. For a text anchor, select native PDF text and
choose `Save Text Anchor to Pinloom` from its context menu. Text may span lines
and pages. A selectable text layer is required; this integration does not run OCR.
There is no PDF Text Clip action. Generic Pinloom Clip and Hyper+S are unchanged.

The card supports Name, Tags, Save, Reselect, Cancel and Connection. A known
failure retains the editable draft; an unconfirmed submission locks its content
and Retry queries the original library with the same capture ID. Closing an
unconfirmed card retains it; Capture resumes it. Unsaved drafts are persisted
under `PinloomPendingCaptures` in the reader profile. Closing the reader preserves
them; Capture restores them after reopening a PDF. A changed or unavailable
document requires reselection and retains its name and tags.

CLI discovery checks `../pinloom_cli.exe`, then `pinloom_cli.exe` beside the reader,
then a valid remembered manual path, in that order. It validates capture protocol
and text capability when needed. Stale absolute bindings cannot block a compatible
paired CLI. Discovery does not depend on the working directory or scan other disks.
Connection supports a manually selected CLI for nonstandard layouts and an
explicit library folder. Its `Use Pinloom default`, `Choose library folder` and
`Keep current library` buttons preserve those distinct choices.

New settings are written to `PinloomIntegration.user.ini` in Sumatra's active
profile (including `-appdata`, portable mode or its normal per-user profile).
Each absent key falls back to the legacy `reader/PinloomIntegration.ini`. An empty
LibraryPath explicitly selects the Pinloom default; an absent key preserves the
legacy library choice. The legacy file is not rewritten. Both files are user data
and must be preserved during upgrades. Failed writes are reported and never
claimed as a remembered binding. Native drafts also require a writable profile.
Failed draft cleanup keeps the card available instead of claiming cancellation
or silently leaving a recoverable request behind. Integration-owned messages and
buttons are English; Windows file/folder pickers retain the operating system language.
With no reader-specific library setting the CLI resolves Pinloom's configured
default. Automatic CLI discovery never changes the library setting.
All PDF anchors open in the bundled reader. Pinloom ignores reader paths saved by older versions. Page, search and rectangle locators keep their original positioning data.
Keep the entire paired package together when moving it to another computer. Pinloom library/PDF paths still need to exist on that computer.

Native text locators use `sumatrapdf.text` v3 with a source signature, ordered
native character endpoints, complete extracted UTF-8 text and first-region
geometry. The reader re-extracts and compares the exact range before acknowledging
positioning; repeated text is not located by first-match search. Limits are
64 KiB UTF-8 and 1,000 selected pages, with explicit refusal and no truncation.
Source identity remains canonical path, size and modification time. Existing
rectangle, page, search and legacy text locators remain supported.

## Build and update

1. Start from the exact upstream revision in `source.json`, then apply `pinloom-customization.patch` with `git apply --check` followed by `git apply`. To rebuild a published release instead, unpack its corresponding complete source archive, which already contains that release's patch.
2. Use the source tree's `scripts/pinloom-build.ps1 -ToolsRoot <isolated-tools>` (also archived as `Compile-Reader.ps1`) with MSVC 14.44.35207, MSBuild 17.14.60.43110 and Windows SDK 10.0.26100.0. The preserved payload inventories, filtered Visual Studio catalog and preparation scripts describe the isolated layout. Run preparation in a separate tools directory, then pass that directory as ToolsRoot.
3. Keep changes small and traceable. The Pinloom executor owns reader changes, build scripts, protocol compatibility and self-tests. The coordinator accepts the complete delivery and publishes Pinloom and its reader together.
4. Assess upstream fixes and security changes explicitly, update the pinned baseline, reapply/review custom patches and run reading, rectangle geometry, repeated/multiline/cross-page text, save/retry/cancel/recovery, library routing and anchor-reopen regression before release. Do not automatically track upstream main.
5. Build `integrations/sumatra/Compile-Preview.ps1 -ReaderSource <pinned-reader-checkout> -OutputDirectory <preview-output>` after the paired reader libraries. This links a separate `PinloomPdfPreview.exe` to the same MuPDF build. It does not replace or require a newer SumatraPDF reader.
6. Stage `reader-manifest.json` with the exact source revision, paired Pinloom version and SHA-256 of every payload file. `Package-Release.ps1 -ReaderDirectory <payload> -PreviewRuntimeDirectory <preview-output>` rejects mismatched or incomplete reader/runtime payloads. The package adds the preview executable, its capabilities/hash manifest, and its source/build script beside the existing corresponding reader source and licenses.

The official automatic update check is disabled in this customization. Its manual update command explains that updates come with Pinloom, preventing it from installing an uncustomized official binary.
Retain the reader's upstream license, copyright and dependency notices. The source archive, build inputs, patches and release checksums accompany each paired release. Existing Pinloom licensing is unchanged.

## DeskGrid PDF nodes on Windows

DeskGrid launches the paired package's **reader/SumatraPDF.exe** directly. The Windows version string
**DeskGridSession** in **040904b0** is **deskgrid.pinloom/v1**. The launched process owns the local pipe
connection and the full Sumatra frame returned in **ready**. Each node gets its own process. An ordinary
reader launch retains its existing profile and instance reuse behavior.

Pass **--deskgrid-session**, the local endpoint name and the absolute PDF path as separate arguments.
For a named page, rectangle or native text selection, append **--deskgrid-locator** and one compact
JSON argument. The locator uses the existing Pinloom library directory and stable anchor ID.

~~~json
{"library":"D:\\Library\\Pinloom","anchorId":"existing-anchor-id"}
~~~

An optional **resourceId** disambiguates a legacy library containing the same anchor ID under multiple
resources. The paired **pinloom_cli.exe** resolves the locator against the anchor database in SQLite
read-only mode. The reader verifies the requested page and bounds, and re-extracts native text at its
saved glyph endpoints. Signed locators also require the captured PDF path, size and modification time.
Legacy page and rectangle anchors are checked against the current document geometry. An unavailable
PDF, password prompt, deleted anchor, changed signature or invalid selection returns an error to the node.

The stream uses newline-delimited UTF-8 JSON. The reader checks the pipe server PID against the HWND
owner in **attach**. The initial child is hidden until **activate**. **layout** uses the native parent
client area. **suspend** retains the same reader, its selection, zoom, page, scroll offsets and any
capture card. Re-entering a named node also checks whether the anchor still resolves to the same
selection. State lasts for the lifetime of that node process. **close** uses the reader's save/cancel
flow. On **release** or disconnection a clean reader exits. A pending capture, modal dialog or modified
annotation keeps the same frame alive for the user to finish. Concurrent readers reserve separate
profile slots. Capture drafts are recoverable in their slot under **deskgrid-reader-profiles**.

Build the reader from the source archive recorded above. The package also supplies
`reader/source/Build-DeskGridReader.ps1`, `reader-profile.patch`, `reader-search.patch` and its `deskgrid` files. From the Pinloom
checkout, use an isolated build directory.

~~~powershell
.\integrations\sumatra\Build-DeskGridReader.ps1 -SourceArchive <paired-SumatraPDF-source.zip> -BuildDirectory build\deskgrid-pdf-session
cmake --build build/file-open --target pinloom_cli pinloom_deskgrid_pdf_native_test
~~~

The reader output is **reader-source/out/rel64/SumatraPDF.exe** under the chosen build directory.
For testing, stage it at **reader/SumatraPDF.exe** beside a parent directory containing the matching CLI,
Qt runtime and SQLite driver. Run **pinloom_deskgrid_pdf_native_test.exe** with the staged reader path
and an evidence directory under the native Qt Windows platform. The test writes isolated PDFs, a
library and newline-delimited event evidence for the actual cross-process windows.

## Verification boundary

Release evidence and candidate evidence are separate. The candidate delivery
records exact binaries, source differences, regression results and actual GUI
flows. Cross-physical-monitor/DPI transitions and abrupt process termination at
commit are not inferred from normal exit/retry tests.

## PDF region previews

The packaged `reader/PinloomPdfPreview.exe` is discovered relative to Pinloom, independently of PATH and the current working directory. An explicitly configured legacy `sumatrapdf-tool.exe` can still render old locators, but native v3 locators require the paired geometry report. Missing, unreadable, changed, encrypted or incompatible PDFs produce an unavailable preview with an English recovery message.

Native rectangles are already in MuPDF's page coordinate system: top-left origin after intrinsic rotation, CropBox and UserUnit. The renderer verifies these values against the current PDF instead of applying the transform twice. Native source size/time mismatches require recapture; legacy rectangles continue to follow their existing coordinates. Source identity uses canonical path, size and modification time, not a content hash.

`pinloom-host/v1` resolve uses one background render and at most four queued unique inputs. Equal inputs share work. Disconnection cancels work only when its last subscriber leaves. PNG caches are bounded, atomically written and keyed by source version, locator, runtime revision and render options; they are rebuildable and never replace Anchor identity. Preview images are 144 DPI with 18 pt context by default, limited to 16384 pixels per dimension, 32 million pixels and 64 MiB encoded data. The whole-page renderer rejects oversized pages before allocation.

Host clients should allow 30 seconds for resolve/open and cancel obsolete resolve sockets. Re-resolve on a new hover or retry, because a retained PNG path does not establish source freshness. The optional `sourceVersion` field is opaque. Native rectangle open waits for the reader acknowledgement and returns `state=located`, `positionVerified=true`; errors remain errors. Other open targets retain `open_requested` semantics. The SuiteApp provider retains its existing synchronous model behavior; this Host queue does not change the SuiteApp SDK or Runtime.

The Win32 configuration flush call can return zero on success; the implementation
checks the actual write and reads the setting back after flushing. See Microsoft's
[WritePrivateProfileString return-value contract](https://learn.microsoft.com/en-us/windows/desktop/api/winbase/nf-winbase-writeprivateprofilestringa).
