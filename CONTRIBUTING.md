# Contributing to Windows Instant Replay (C++23)

1. Fork the repository and create a feature branch.
2. Build with CMake + MSVC C++23 (`cmake -S . -B build -G "Visual Studio 17 2022" -A x64 && cmake --build build --config Release`).
3. Run `WindowsInstantReplay.exe --self-test` and confirm all 6 native Win32 LBBDSA programmatic gates pass.
4. Open a pull request describing your changes and attach LBBDSA verification results.
