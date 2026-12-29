# v0.6 · Thread Pool and Attendance Service

[Source at v0.6](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.6) · [Changes since v0.5](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/compare/v0.5...v0.6) · [Commit 3d9f6d4](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/commit/3d9f6d497ccee746612f625046bf0fdc904b9338)

The server hands each completed upload to a single worker. The worker extracts the descriptor and records a successful 1:1 check or 1:N match.

- [src/server.cpp](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/blob/v0.6/src/server.cpp)
- [src/db.cpp](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/blob/v0.6/src/db.cpp)

[All nine milestones](../) · [Project history](../../README.md#version-history)
