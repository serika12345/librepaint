# LibrePaint

[日本語版](README.ja.md)

LibrePaint is an independently maintained, cross-platform digital painting application derived from Krita. The project develops LibrePaint as a standalone product across desktop and mobile platforms, covering application behavior, user interface, branding, packaging, and operating-system integration.

## Project Direction

| Area | Policy |
| --- | --- |
| Product scope | Maintain LibrePaint as a complete application combining shared core modules and platform-specific integrations |
| Target platforms | Windows, macOS, Linux, Android including Android on ChromeOS, iOS/iPadOS, and other targets supported by the codebase and Qt |
| Shared codebase | Keep painting, document handling, and UI workflows in shared code, and limit platform-specific code to OS boundaries |
| Compatibility | Keep existing artwork, resources, and technical identifiers compatible; document breaking migrations explicitly |
| Distribution | Provide reproducible builds, native packages, automated verification, and release artifacts for each target platform |

Downloads, system requirements, and release notes are published on [GitHub Releases](https://github.com/serika12345/librepaint/releases).

## Features Unavailable by Platform

The table below lists features unavailable on specific platforms. Features specific to one operating system or device, such as Spotlight on macOS or the S Pen on Android, are outside the scope of this table.

| Platform | Unavailable features |
| --- | --- |
| Linux | File thumbnails when using the AppImage without system Python 3 |
| Windows | File thumbnails when using the portable ZIP archive |
| macOS | None |
| Android | Python plugins, G'MIC filters, the small color selector docker, OpenColorIO display color management, PDF and camera RAW import, HEIF import and export, video import, video export in formats other than MP4, WebM, and GIF, and file thumbnails outside the LibrePaint documents folder |
| iPadOS | Python plugins, G'MIC filters, the small color selector docker, video import, video export in formats other than MP4 and GIF, and file thumbnails for `.procreate` and `.clip` |

## Documentation

The [development manual](docs/architecture/DEVELOPMENT.md), written in Japanese, covers environment setup, builds, testing, and release procedures. The [architecture guide](docs/architecture/README.md), also in Japanese, describes module boundaries and runtime paths.

## License and Upstream

LibrePaint is a derivative work of [Krita](https://krita.org/) distributed under the GNU General Public License Version 3. Individual source files and bundled components carry their own compatible licenses; see [`COPYING`](COPYING) and per-file license notices for the exact terms.

Krita is developed by the Krita Foundation, KDE, and Krita contributors. LibrePaint is maintained independently by LibrePaint contributors. For the original project and its history, see the upstream [graphics/krita](https://invent.kde.org/graphics/krita) repository.
