# Watch Dogs (`watchdogs-nx`) — Port Notes

Game-specific fixes, censuses, XDK `2.0.21256.16384` hook/offset findings, and decisions for Watch Dogs (Title ID `555308B7`, Title Update 1).

## Inputs & Verification
- **Target Executable:** `dlc-update/update/disc001/game.xex` (TU1, `13,619,200` B, `EntryPoint = 0x824C6FD8`, `ImageBase = 0x82000000`, `MappedImageSize = 0x21F0000` / `33.94 MB`, `MediaID = 3547CA94`, `Ver = 00000103`, XDK `2.0.21256.16384`, `D3D9`).
- **Base Cryptographic Match:** `tu00000003_00000000` SHA-1 RSA digests verified against `disc1/default.xex`, `disc2/default.xex`, and `disc2/game.xex`.
- **DLCs (5 STFS LIVE packages, 2.53 GB):** Bad Blood Part 1 & 2, Digital Trip Conspiracy!, Season Pass, ULC Pack.
