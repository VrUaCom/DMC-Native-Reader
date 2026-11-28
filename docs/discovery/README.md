# Native Reader discovery maintenance

The generated README release table is synchronized by `tools/sync_public_release_table.py`. The GitHub Actions workflow runs on public release events and daily (the scheduled fallback also handles releases created by workflow tokens). It verifies published package bytes against GitHub's reported SHA-256 and sizes when available within the size bound. It never executes packages, promotes runtime acceptance, or modifies technical sections. Verification skips are explicitly recorded in the downloadable CI audit report. It pushes only a changed README block to main; branch protection or permission failures stop publication rather than forcing a push.

Offline regression: `python tools/test_sync_public_release_table.py`.
Manual read-only byte audit: `python tools/sync_public_release_table.py --verify-report release-byte-audit.json`.
Manual generation: `python tools/sync_public_release_table.py --write`.

The Modding Hub independently refreshes its release inventory from the same GitHub release metadata. The reviewed capability matrix is a distinct evidence record. See [launch kit](launch-kit.md) for owner-controlled external publishing and measurement.
