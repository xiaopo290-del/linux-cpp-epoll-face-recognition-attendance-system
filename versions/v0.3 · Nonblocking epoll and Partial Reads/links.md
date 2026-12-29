# v0.3 · Nonblocking epoll and Partial Reads

[Source at v0.3](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.3) · [Changes since v0.2](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/compare/v0.2...v0.3) · [Commit eac8aa6](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/commit/eac8aa6a8c03eacc95e1af7fdfef3170205cedf6)

Each socket keeps its own incomplete frame. If a client pauses halfway through a message, the event loop can serve other connections.

- [src/server.cpp](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/blob/v0.3/src/server.cpp)
- [include/protocol.hpp](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/blob/v0.3/include/protocol.hpp)

[All nine milestones](../) · [Project history](../../README.md#version-history)
