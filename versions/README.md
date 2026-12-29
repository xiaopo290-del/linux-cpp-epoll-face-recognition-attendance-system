# Release Milestones (`v0.1` – `v1.0`)

This directory indexes all ten tagged milestones of the Linux C++17 facial recognition attendance system in chronological order. Each folder preserves the historical milestone summary and links directly to its Git tag, commit diff, and archived verification artifacts.

**Current latest release:** [`v1.0`](v1.0%20%C2%B7%20Prepared%20Statements%2C%20Parallel%20ResNet%20and%20Benchmarks/links.md)

| Tag | Milestone | Summary | Notes |
| :--- | :--- | :--- | :--- |
| [v0.1](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.1) | TCP Sockets and TLV Framing | CMake setup, Linux TCP listener, `epoll` loop, 8-byte network-order TLV header | [links.md](v0.1%20%C2%B7%20TCP%20Sockets%20and%20TLV%20Framing/links.md) |
| [v0.2](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.2) | MySQL Schema and User Accounts | Initial `user_info`, `face_features`, and `attendance` tables; header-first replies | [links.md](v0.2%20%C2%B7%20MySQL%20Schema%20and%20User%20Accounts/links.md) |
| [v0.3](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.3) | Nonblocking epoll and Partial Reads | Nonblocking sockets with per-connection framing buffers; stalled-peer isolation | [links.md](v0.3%20%C2%B7%20Nonblocking%20epoll%20and%20Partial%20Reads/links.md) |
| [v0.4](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.4) | Face Descriptors and Matching | 68-point alignment + 128-D ResNet embeddings; Euclidean vs cosine comparison | [links.md](v0.4%20%C2%B7%20Face%20Descriptors%20and%20Matching/links.md) |
| [v0.5](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.5) | LFW Evaluation Pipeline | Repeatable 4-process cached LFW evaluator with balanced per-fold sampling | [links.md](v0.5%20%C2%B7%20LFW%20Evaluation%20Pipeline/links.md) |
| [v0.6](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.6) | Thread Pool and Attendance Service | End-to-end enrollment, 1:1/1:N matching, bounded queue, single socket owner | [links.md](v0.6%20%C2%B7%20Thread%20Pool%20and%20Attendance%20Service/links.md) |
| [v0.7](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.7) | Regression Tests and 300 LFW Pairs | Isolated MySQL test harness, restart reload verification, 300-pair LFW sample | [links.md](v0.7%20%C2%B7%20Regression%20Tests%20and%20300%20LFW%20Pairs/links.md) |
| [v0.8](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.8) | Full LFW Benchmark and Error Analysis | All 6,000 LFW pairs (5,391 scored, 98.96% acc), Python 5-point control, error audit | [links.md](v0.8%20%C2%B7%20Full%20LFW%20Benchmark%20and%20Error%20Analysis/links.md) |
| [v0.9](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.9) | Backpressure and Service Reliability | `EPOLLOUT` write buffering, split control/image pools, `fsync`+rename, ASan/TSan | [links.md](v0.9%20%C2%B7%20Backpressure%20and%20Service%20Reliability/links.md) |
| **[v1.0](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v1.0)** *(latest)* | **Prepared Statements, Parallel ResNet and Benchmarks** | **`MYSQL_STMT` + `DbPool`, `thread_local` ResNet (`2.71×` CV QPS, `2.07×` DB QPS), calibrated cosine (`99.22%` CV acc, EER `0.890%`), 50-ID 1:N gallery** | **[links.md](v1.0%20%C2%B7%20Prepared%20Statements%2C%20Parallel%20ResNet%20and%20Benchmarks/links.md)** |

[Back to main README](../README.md#version-history) · [Slide view](../docs/milestones.svg)
