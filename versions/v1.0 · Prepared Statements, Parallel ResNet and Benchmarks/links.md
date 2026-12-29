# v1.0 · Prepared Statements, Parallel ResNet and Benchmarks

[Source at v1.0](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v1.0) · [Changes since v0.9](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/compare/v0.9...v1.0) · [Commit f6e0c89](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/commit/f6e0c892b0bdca44e9fcf8b5139269bdda82f65d)

Upgraded the data-access layer to MySQL C API prepared statements (`MYSQL_STMT`) with a bounded thread-safe `DbPool`, widened `feature_path` to `VARCHAR(255)` with 1,056-byte `feature_blob` dual-write consistency and explicit `user_info.role`, replaced the global ResNet inference mutex with lock-free `thread_local` model instances (`FACE_SERIAL_NET=1` A/B toggle), added 10-fold CV calibrated cosine mode (`--calibrated-cosine`, `>= 0.9100`), `sigaction` + `eventfd` instant shutdown, and 15-second token TTL.

- **LFW 6,000-pair calibration**: Calibrated cosine (`>= 0.9100`) achieved **99.22% ± 0.40%** 10-fold CV accuracy (`FAR 0.48%`, `FRR 1.09%`, `EER 0.890%`, `AUC 0.99856`), outperforming default Euclidean `<= 0.60` (`98.96%`, `EER 0.928%`) while proving why uncalibrated `cosine > 0.60` yields `100%` FAR.
- **Ubuntu 22.04 concurrency benchmarks**: 4-client 1:1 face check-in throughput increased **2.71×** (`2.60 -> 7.05 QPS`, P99 `1,597 -> 585 ms`), authenticated DB query throughput increased **2.07×** (`336.2 -> 696.9 QPS`, 8-client P50 `23.25 -> 10.05 ms`), 50-identity live 1:N LFW gallery achieved **44/50** Top-1 (`97.8%` on scorable probes, P50 `393 ms`), and Release, ASan (`detect_leaks=1`), and TSan all passed with zero defects.

- [results/v1.0/bench_v10.json](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/blob/v1.0/results/v1.0/bench_v10.json)
- [results/v1.0/lfw6000_roc_eer_summary.json](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/blob/v1.0/results/v1.0/lfw6000_roc_eer_summary.json)
- [results/v1.0/asan.log](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/blob/v1.0/results/v1.0/asan.log)
- [results/v1.0/tsan.log](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/blob/v1.0/results/v1.0/tsan.log)
- [src/db.cpp](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/blob/v1.0/src/db.cpp)
- [src/vision.cpp](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/blob/v1.0/src/vision.cpp)
- [src/server.cpp](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/blob/v1.0/src/server.cpp)

[All ten milestones](../) · [Project history](../../README.md#version-history)
