# Design and Implementation of a Facial Recognition Attendance System on Linux with epoll-Based I/O Multiplexing and a Worker Thread Pool

**C++17 client–server architecture · Nonblocking TCP · Worker thread pool · OpenCV · dlib · MySQL**

**[Versions](versions/)** · [Slide view](docs/milestones.svg) · [v0.1](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.1) · [v0.2](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.2) · [v0.3](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.3) · [v0.4](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.4) · [v0.5](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.5) · [v0.6](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.6) · [v0.7](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.7) · [v0.8](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.8) · [v0.9](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.9) · [v1.0](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v1.0)

The server uses `epoll` to monitor multiple TCP connections. When a client sends only part of a message, the event loop saves those bytes and continues serving other clients. Once a photo upload is complete, the server passes it to a worker through a bounded queue.

OpenCV and dlib turn each face into a 128-dimensional descriptor. The server verifies a claimed identity (1:1) or searches enrolled users (1:N), then records successful check-ins in MySQL via prepared statements (`MYSQL_STMT`) and a bounded connection pool (`DbPool`). The project includes sanitizer-verified concurrency regressions, a 6,000-pair LFW ROC/EER calibration benchmark, and Ubuntu 22.04 live stress benchmarks.

[Version history](#version-history) · [How it works](#how-it-works) · [Benchmark](#benchmark) · [Concurrency stress](#concurrency-stress-and-1n-gallery-benchmarks) · [Run locally](#run-locally) · [Reproduce the results](#reproduce-the-results)

## Version history

The numbered milestones follow a single development sequence reconstructed from saved source snapshots and test logs. Solid arrows show the next version. Dotted lines connect each version to a benefit and a remaining limitation.

<!-- ITERATION_TREE_START -->
```mermaid
flowchart TB
    classDef stage fill:#10283D,stroke:#46CEFF,color:#DFF7FF,stroke-width:2px
    classDef latest fill:#093936,stroke:#55F1BD,color:#EEFFFA,stroke-width:3px
    classDef gain fill:#122D35,stroke:#38968B,color:#AEF5DD
    classDef risk fill:#271D3D,stroke:#9070CB,color:#E6D6FF
    subgraph S1[" "]
        direction LR
        G1["GAIN<br/>Ping protocol"]:::gain -.- V1(["v0.1<br/>TCP framing"]):::stage -.- R1["LIMIT<br/>Blocking reads"]:::risk
    end
    style S1 fill:#0B1425,stroke:#284966,stroke-width:1px
    subgraph S2[" "]
        direction LR
        G2["GAIN<br/>Account schema"]:::gain -.- V2(["v0.2<br/>MySQL accounts"]):::stage -.- R2["LIMIT<br/>Shared connection"]:::risk
    end
    style S2 fill:#0B1425,stroke:#284966,stroke-width:1px
    subgraph S3[" "]
        direction LR
        G3["GAIN<br/>Buffered reads"]:::gain -.- V3(["v0.3<br/>Nonblocking epoll"]):::stage -.- R3["LIMIT<br/>Half-close data loss"]:::risk
    end
    style S3 fill:#0B1425,stroke:#284966,stroke-width:1px
    subgraph S4[" "]
        direction LR
        G4["GAIN<br/>Metric comparison"]:::gain -.- V4(["v0.4<br/>Face descriptors"]):::stage -.- R4["LIMIT<br/>Only 3 test pairs"]:::risk
    end
    style S4 fill:#0B1425,stroke:#284966,stroke-width:1px
    subgraph S5[" "]
        direction LR
        G5["GAIN<br/>Balanced sampling"]:::gain -.- V5(["v0.5<br/>LFW evaluator"]):::stage -.- R5["LIMIT<br/>Merged failure types"]:::risk
    end
    style S5 fill:#0B1425,stroke:#284966,stroke-width:1px
    subgraph S6[" "]
        direction LR
        G6["GAIN<br/>Single socket owner"]:::gain -.- V6(["v0.6<br/>Attendance service"]):::stage -.- R6["LIMIT<br/>Synchronous queries"]:::risk
    end
    style S6 fill:#0B1425,stroke:#284966,stroke-width:1px
    subgraph S7[" "]
        direction LR
        G7["GAIN<br/>Restart verified"]:::gain -.- V7(["v0.7<br/>Regression suite"]):::stage -.- R7["LIMIT<br/>Only 300 pairs"]:::risk
    end
    style S7 fill:#0B1425,stroke:#284966,stroke-width:1px
    subgraph S8[" "]
        direction LR
        G8["GAIN<br/>16 false accepts found"]:::gain -.- V8(["v0.8<br/>6,000 LFW pairs"]):::stage -.- R8["LIMIT<br/>609 unscored pairs"]:::risk
    end
    style S8 fill:#0B1425,stroke:#284966,stroke-width:1px
    subgraph S9[" "]
        direction LR
        G9["GAIN<br/>Bounded I/O and jobs"]:::gain -.- V9(["v0.9<br/>Service reliability"]):::stage -.- R9["LIMIT<br/>One scan at a time"]:::risk
    end
    style S9 fill:#0B1425,stroke:#284966,stroke-width:1px
    subgraph S10[" "]
        direction LR
        G10["GAIN<br/>2.71x CV & 2.07x DB QPS"]:::gain -.- V10(["v1.0<br/>Parallel ResNet & DbPool"]):::latest -.- R10["LIMIT<br/>No web gateway or liveness"]:::risk
    end
    style S10 fill:#0B1425,stroke:#284966,stroke-width:1px
    S1 --> S2 --> S3 --> S4 --> S5 --> S6 --> S7 --> S8 --> S9 --> S10
    linkStyle 20,21,22,23,24,25,26,27,28 stroke:#299DC9,stroke-width:3px
    linkStyle default stroke:#5487A8,stroke-width:2px
```

### v0.1 · TCP and TLV framing

- **Change** — Set up CMake, a Linux TCP listener, an epoll loop, a two-worker pool and a ping client. Each [type-length-value frame](include/protocol.hpp) starts with an 8-byte header containing two 32-bit integers in network byte order.
- **Benefit** — A small request and reply made it possible to check the network path before testing recognition.
- **Limit** — The first server waited for a complete frame in a blocking read. One client sending only part of a header could stall every other client. Image commands still returned placeholder replies.

### v0.2 · MySQL accounts and attendance records

- **Change** — Defined [tables](sql/schema.sql) for users, feature file paths and check-in times. The client began reading the reply header before reading its declared payload.
- **Benefit** — Registration and password-check helpers had a persistent account model. The client could read a short reply such as `pong` without waiting for a full buffer.
- **Limit** — The database prototype shared a single connection. The ping client could verify communication, but it could not yet register a face or write a check-in.

### v0.3 · Nonblocking epoll and partial reads

- **Change** — Made the sockets nonblocking and kept unfinished frames in a buffer for each connection. The event loop could return to other clients when a read ran out of data.
- **Benefit** — With one peer paused halfway through a frame, 200 other client requests completed.
- **Limit** — Early cleanup logic could discard buffered data when a peer closed its sending side. The final [network regression](scripts/verify.py) explicitly covers this case.

### v0.4 · Face descriptors and distance rules

- **Change** — Extended the [68-point pipeline](src/vision.cpp) to report Euclidean distance alongside cosine similarity. Added a [five-point dlib comparison](src/official5.cpp). The 68 landmarks give 136 coordinates for face geometry. The ResNet model produces a separate 128-value descriptor for matching.
- **Benefit** — A [known different-person pair](results/provider68.log) scored 0.833324 in Euclidean distance and 0.820128 in cosine similarity. The distance rule correctly rejected the pair. The rule `cosine > 0.6` accepted it.
- **Limit** — Three public test pairs could check the expected decisions, but could provide little evidence about the overall error rate. The two pipelines also differ in preprocessing.

### v0.5 · Repeatable LFW evaluation

- **Change** — Built an [LFW evaluator](src/lfw_eval.cpp) that reads the image indices in the pair list, caches descriptors and writes one row per pair. The [runner](scripts/lfw.sh) splits work across four processes and merges rows in pair order.
- **Benefit** — Sampling both classes in every fold fixed an early mistake. Taking only the first rows of a fold selected same-person pairs exclusively.
- **Limit** — A pair receives no score if either photo contains zero or multiple detected faces. The C++ output combines those cases under `face_count`.

### v0.6 · Worker pool and attendance service

- **Change** — Connected enrollment, login, photo upload, matching and attendance writes in the [server](src/server.cpp). The event loop removes a completed image request from epoll and transfers its socket to one worker. The [database layer](src/db.cpp) opens a separate connection for each operation.
- **Benefit** — Two workers can decode images and detect faces concurrently. Each request has one socket owner, the queue holds at most 32 waiting jobs, and workers release the queue lock before processing images.
- **Limit** — Shared ResNet inference runs under a mutex. Login and history queries can still slow the event loop when MySQL responds slowly. The full command-line workflow arrived in v0.7.

### v0.7 · End-to-end regression and 300 pairs

- **Change** — Completed the [client](src/client.cpp) and added a [temporary MySQL test instance](scripts/verify-vm.sh). Tests now verify permissions, rejected check-ins, database rows, administrative edits and feature reload after a restart.
- **Benefit** — The [regression log](results/verification.log) shows 12 photo check-ins from six clients with 12 distinct record IDs, 100 ping requests during the same run and a successful 1:N lookup after restart. The [300-pair sample](results/lfw300.csv) yielded 269 correct decisions, one false rejection and 30 unscored pairs.
- **Limit** — The sample contained no false accepts. Only 136 different-person pairs were scored, so the sample could easily miss rare errors.

### v0.8 · Full LFW evaluation and reference comparison

- **Change** — Evaluated all 6,000 LFW pairs with the project’s C++ pipeline. Added a [Python dlib control](scripts/lfw_control.py), [per-fold results](results/by_fold.csv) and [checks for invalid evaluation files](scripts/test_audit.py).
- **Benefit** — All 300 original rows matched the full rerun exactly. The additional 5,700 pairs exposed 16 false accepts and 39 more false rejections. The [review list](results/review_cases.csv) identifies each error and unscored pair.
- **Limit** — LFW measures pair verification. A deployment would need separate tests for gallery search, camera capture, spoof resistance and real attendance conditions.

### v0.9 · Backpressure, bounded work and recoverable enrollment

- **Change** — Buffer partial writes with EPOLLOUT, move authentication and SQL to a separate pool, validate image headers before decoding, and publish feature files with fsync and atomic rename.
- **Benefit** — A slow connection no longer holds up other clients while waiting to write. Copy-on-write snapshots give 1:1 checks a direct ID lookup. The evaluator records per-image face counts and shares its cache across four processes.
- **Limit** — The server accepts one outstanding anonymous scan to protect the image queue. Shared inference still runs under a mutex. A lost commit acknowledgment requires reconciliation between MySQL and the feature directory.

### v1.0 · Prepared statements, lock-free parallel ResNet and full concurrency benchmarks

- **Change** — Replaced string queries and per-op connections with [MYSQL_STMT prepared statements and a bounded DbPool](src/db.cpp), widened `feature_path` to `VARCHAR(255)` with 1,056-byte `feature_blob` dual-write and `user_info.role`, eliminated the global ResNet mutex via [thread-local model instances](src/vision.cpp) (with `FACE_SERIAL_NET=1` A/B toggle), and added calibrated cosine (`--calibrated-cosine`), `sigaction`/`eventfd` instant shutdown and 15-second token TTL in [the server](src/server.cpp).
- **Benefit** — On Ubuntu 22.04 (4 vCPU, 8 GB), 4-client 1:1 check-in throughput jumped 2.71x (2.60 to 7.05 QPS, P99 1,597 to 585 ms) and DB auth+query throughput jumped 2.07x (336.2 to 696.9 QPS). 10-fold CV calibrated cosine (`>= 0.9100`) reached 99.22% accuracy (EER 0.890%, AUC 0.99856) on LFW 6,000 pairs; Release, ASan and TSan all passed.
- **Limit** — Physical webcam capture, spoof/liveness detection, TLS and an external HTTP/REST gateway layer remain out of scope for the core TCP/TLV service.

<!-- ITERATION_TREE_END -->

<details>
<summary>Extend the timeline</summary>

Append one entry to [the milestone list](docs/iteration-tree.json). Copy the last entry, increase its version number and update the labels and notes. The [generator](scripts/render_iteration_tree.py) uses list order to connect versions and highlights the last entry. It updates the diagram and all version notes together.

~~~bash
python3 scripts/render_iteration_tree.py
python3 scripts/render_iteration_tree.py --check
~~~

Commit the JSON and README together. The generator runs locally with the Python standard library. GitHub renders the embedded Mermaid block.

</details>

### Milestone summary

| Release | Milestone | Key Engineering Gain | Verified Evidence |
| :--- | :--- | :--- | :--- |
| [v0.1](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.1) | TCP and TLV framing | CMake build, `epoll` listener, 8-byte network-order TLV frame, ping client | [v0.1 notes](versions/v0.1%20%C2%B7%20TCP%20Sockets%20and%20TLV%20Framing/links.md) |
| [v0.2](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.2) | MySQL schema and accounts | Persistent `user_info`, `face_features`, `attendance` tables; header-first reads | [v0.2 notes](versions/v0.2%20%C2%B7%20MySQL%20Schema%20and%20User%20Accounts/links.md) |
| [v0.3](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.3) | Nonblocking epoll & partial reads | Per-connection read buffers; 200 clients unaffected by a stalled peer | [v0.3 notes](versions/v0.3%20%C2%B7%20Nonblocking%20epoll%20and%20Partial%20Reads/links.md) |
| [v0.4](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.4) | Face descriptors & matching | 68-point alignment + 128-D ResNet; proved Euclidean beats uncalibrated `cosine > 0.6` | [v0.4 notes](versions/v0.4%20%C2%B7%20Face%20Descriptors%20and%20Matching/links.md) |
| [v0.5](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.5) | LFW evaluation pipeline | 4-process cached evaluator with balanced per-fold class sampling | [v0.5 notes](versions/v0.5%20%C2%B7%20LFW%20Evaluation%20Pipeline/links.md) |
| [v0.6](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.6) | Thread pool & attendance service | End-to-end enrollment, 1:1/1:N matching, single socket owner per job | [v0.6 notes](versions/v0.6%20%C2%B7%20Thread%20Pool%20and%20Attendance%20Service/links.md) |
| [v0.7](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.7) | Regression suite & 300 pairs | Isolated MySQL test harness, restart reload verification, 300-pair LFW sample | [v0.7 notes](versions/v0.7%20%C2%B7%20Regression%20Tests%20and%20300%20LFW%20Pairs/links.md) |
| [v0.8](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.8) | Full 6,000-pair LFW benchmark | All 10 LFW folds (5,391 scored, 98.96% acc), Python 5-point control, error audit | [v0.8 notes](versions/v0.8%20%C2%B7%20Full%20LFW%20Benchmark%20and%20Error%20Analysis/links.md) |
| [v0.9](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.9) | Backpressure & reliability | `EPOLLOUT` write buffering, split control/image pools, `fsync`+rename, ASan/TSan | [v0.9 notes](versions/v0.9%20%C2%B7%20Backpressure%20and%20Service%20Reliability/links.md) |
| **[v1.0](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v1.0)** | **Prepared statements, parallel ResNet & benchmarks** | **`MYSQL_STMT` + `DbPool`, `thread_local` ResNet (`2.71×` CV QPS, `2.07×` DB QPS), calibrated cosine (`99.22%`, EER `0.890%`), 50-ID 1:N gallery** | **[v1.0 notes](versions/v1.0%20%C2%B7%20Prepared%20Statements%2C%20Parallel%20ResNet%20and%20Benchmarks/links.md)** |

## How it works

1. **Receive.** The local client requests a 32-byte upload token (valid for 15 seconds) and returns it on the same connection. Frames use an explicit `int32_t` network-order TLV header (`type`, `length`) with up to 1,000 bytes per chunk and a 4 MiB image limit. The `epoll` loop closes stalled requests after 20 seconds without progress, caps total pending time at 120 seconds, watches up to 256 pending connections, and resumes partial replies on `EPOLLOUT`. Workers enforce a five-second write deadline, and `sigaction` + `eventfd` wakes the loop immediately on `SIGINT`/`SIGTERM`.
2. **Align.** Only JPEG and PNG inputs up to 8,192 pixels per side and 16 million pixels total pass the header check. OpenCV decodes the image (with internal threading disabled via `cv::setNumThreads(0)`) and caps its longest side at 900 pixels. dlib HOG detects faces on an equalized grayscale image. With exactly one detection, the 68-point shape predictor locates landmarks on the color image and aligns a 150 × 150 face crop.
3. **Match.** Each image worker runs its own `thread_local` ResNet instance (`FACE_SERIAL_NET=1` restores the legacy global mutex for A/B benchmarking) to extract a 128-dimensional descriptor. A 1:1 check compares against the signed-in user's descriptor via a copy-on-write snapshot; a 1:N scan searches all enrolled descriptors for the closest match. The server defaults to Euclidean distance `<= 0.60`, and also provides `--calibrated-cosine` (`cosine >= 0.9100`, calibrated via 10-fold CV on LFW).
4. **Record.** Every SQL statement runs through parameterized `MYSQL_STMT` prepared statements over a bounded, thread-safe `DbPool` (`FACE_DB_POOL_SIZE`, default 8). `user_info` stores explicit `role ENUM('normal','admin')` alongside salted `crypt_r` hashes; `face_features` widens `feature_path` to `VARCHAR(255)` and dual-writes the exact 1,056-byte descriptor binary into `feature_blob` (`BLOB`) alongside the atomically published file (`fsync` + `rename`); `attendance` adds the composite index `idx_attendance_user_time(user_id, check_time)`. At startup, the server reloads descriptors from local files with automatic fallback to `feature_blob`.

**Concurrency.** Both the control pool (`FACE_CTRL_WORKERS`, default 4) and the image pool (`FACE_IMG_WORKERS`, default 4) are runtime-configurable with bounded queues (`FACE_QUEUE_CAP`, default 32). The control pool handles authentication and database queries; the image pool handles completed photo uploads without blocking short commands. Concurrent anonymous 1:N scans are capped via `FACE_MAX_ANON_SCANS` (default 1) so unauthenticated traffic cannot starve authenticated check-ins or enrollment.

**Verification.** See the [v1.0 verification log](results/v1.0/verify_v10.log), [v1.0 ASan run](results/v1.0/asan.log) (`detect_leaks=1`), [v1.0 TSan run](results/v1.0/tsan.log), and the earlier [v0.9 regression](results/v0.9/regression.log), [v0.9 ASan](results/v0.9/asan.log) and [v0.9 TSan](results/v0.9/tsan.log). The suite covers schema/role/BLOB parity, SQL injection rejection, 15-second token expiration, calibrated cosine accept/reject, a 42-upload burst, stalled clients, database rollback after file publication, and same-name registration races.

## Benchmark

### LFW 6,000-pair verification and threshold calibration

**v0.9 rerun.** The [new 300-pair sample](results/v0.9/lfw300.csv) uses exactly the v0.8 sample indices. All 300 decisions and all 270 measured distances matched the earlier sample. Of the 30 unscored pairs, 10 had a missing detection (`zero_face`) and 20 had multiple detections (`multi_face`). The v0.8 full run below retains its original combined `face_count` status.

The full [C++ LFW run](results/lfw6000.csv) covers all 10 standard folds of Labeled Faces in the Wild (3,000 same-person pairs and 3,000 different-person pairs across 7,701 distinct photos of 4,281 identities), re-analyzed in v1.0 with [ROC/EER and 10-fold CV calibration](results/v1.0/lfw6000_roc_eer_summary.json):

~~~text
6,000 attempted pairs
├── 5,391 scored                                         89.85% coverage
│   ├── 5,335 correct (default Euclidean <= 0.60)        98.96% of scored pairs
│   │   ├── 2,631 same-person matches
│   │   └── 2,704 different-person rejections
│   └──    56 incorrect
│       ├──    16 false accepts                           0.59% FAR
│       └──    40 false rejections                        1.50% FRR
└──   609 unscored (single-face filter)
    ├──   329 same-person pairs
    └──   280 different-person pairs
~~~

**Across all 6,000 attempts, default Euclidean `<= 0.60` achieved 88.92% overall accuracy (5,335 / 6,000), while 10-fold CV calibrated cosine (`>= 0.9100`) improved scored accuracy to 99.22% ± 0.40% (5,350 / 5,391 = 99.24% fixed-threshold accuracy on all scored pairs, 89.17% across all 6,000 attempts).**

| Decision Rule / Pipeline | Scored Pairs | Accuracy (Scored) | FAR | FRR | ROC-AUC | EER | Notes |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :--- |
| Uncalibrated spec `cosine > 0.60` (`--pdf-cosine`) | 5,391 | 49.55% | 100.00% | 0.00% | — | — | Min observed cosine is `0.7171`; accepts all 2,720 negatives |
| Default C++ Euclidean `<= 0.60` | 5,391 | 98.96% | 0.59% | 1.50% | 0.99840 | 0.928% (`d=0.6226`) | `TP=2631, FN=40, FP=16, TN=2704` |
| 10-fold CV C++ Euclidean (`mean th=0.6174`) | 5,391 | 98.91% ± 0.45% | 1.07% | 1.12% | 0.99840 | 0.928% | Out-of-fold threshold selection |
| **10-fold CV C++ Calibrated Cosine (`--calibrated-cosine`, `>= 0.9100`)** | **5,391** | **99.22% ± 0.40%** | **0.48%** | **1.09%** | **0.99856** | **0.890% (`cos=0.9067`)** | **Fixed `>= 0.9100`: `TP=2642, FN=29, FP=12, TN=2708` (99.24%)** |
| Independent Python 5-point control (`L2 <= 0.60`) | 5,233 | 98.78% | — | — | — | — | 5,079 / 5,112 agreement on jointly scored pairs |

- **Why uncalibrated `cosine > 0.60` fails.** dlib's 128-D ResNet embeddings sit in a narrow positive cone where even different-person pairs have a mean cosine similarity of `0.8548 ± 0.0369` (minimum `0.7171`). Calibrating the cosine threshold to `0.9100` removes the anisotropy bias and reduces both false accepts (`16 -> 12`) and false rejections (`40 -> 29`) compared with `L2 <= 0.60`. Keep `--pdf-cosine` for controlled diagnostics only.
- **Published reference.** [dlib](https://dlib.net/face_recognition.py.html) reports 99.13% without repeated jitter, 99.3% with 10 jitters and 99.38% with 100. Different preprocessing and the exclusion of unscored pairs prevent a direct comparison. The [jitter checks](results/control_jitter.csv) covered four [upstream test images](https://github.com/ageitgey/face_recognition/tree/master/tests/test_images).

![Version Evolution and LFW Scale](results/v1.0/chart1_version_evolution_lfw.png)

![Intra-class vs Inter-class Score Distributions](results/v1.0/chart2_score_distributions.png)

![ROC Curve and FAR/FRR/EER Trade-off](results/v1.0/chart3_roc_far_frr_eer.png)

![Confusion Matrices Across Decision Rules](results/v1.0/chart4_confusion_matrices.png)

### Concurrency stress and 1:N gallery benchmarks

Measured live on Ubuntu 22.04 (4 vCPU, 7.7 GiB RAM, MySQL 8.0.28, `g++-11 -O2`) using [`scripts/stress_bench.py`](scripts/stress_bench.py). Raw JSON logs are archived in [`results/v1.0/bench_v09.json`](results/v1.0/bench_v09.json) and [`results/v1.0/bench_v10.json`](results/v1.0/bench_v10.json).

| Workload | Concurrency | v0.9 Baseline (2w + `net_lock`, no pool) | v1.0 Serial A/B (`FACE_SERIAL_NET=1`, 4w) | v1.0 Parallel (`thread_local` ResNet + `DbPool`, 4w) | Speedup / Change (`v1.0` vs `v0.9`) |
| :--- | :---: | :---: | :---: | :---: | :---: |
| **1:1 Face Check-In (`punch`)** | 1 client | 2.41 QPS (P50 414 ms) | 2.40 QPS (P50 417 ms) | 2.47 QPS (P50 403 ms) | 1.02× (single-stream parity) |
| **1:1 Face Check-In (`punch`)** | 2 clients | 2.59 QPS (P99 844 ms) | 2.54 QPS (P99 820 ms) | 4.05 QPS (P99 519 ms) | **1.56× QPS**, P99 **-38.5%** |
| **1:1 Face Check-In (`punch`)** | 4 clients | 2.60 QPS (P50 1,532 / P99 1,597 ms) | 2.56 QPS (P50 1,553 / P99 1,606 ms) | **7.05 QPS** (P50 565 / P99 **585 ms**) | **2.71× QPS**, P99 **-63.4%** |
| **1:1 Face Check-In (`punch`)** | 8 clients | 2.61 QPS (P50 3,046 / P99 3,079 ms) | 2.58 QPS (P50 3,098 / P99 3,102 ms) | **6.93 QPS** (P50 1,072 / P99 **1,192 ms**) | **2.66× QPS**, P99 **-61.3%** |
| **DB Auth + Query (`LOGIN + NORMAL_QUERY`)** | 4 clients | 325.5 QPS (P50 11.78 ms) | 561.3 QPS (P50 6.75 ms) | **540.0 QPS** (P50 6.99 ms) | **1.66× QPS**, P50 **-40.7%** |
| **DB Auth + Query (`LOGIN + NORMAL_QUERY`)** | 8 clients | 336.2 QPS (P50 23.25 ms) | 665.6 QPS (P50 10.67 ms) | **696.9 QPS** (P50 **10.05 ms**) | **2.07× QPS**, P50 **-56.8%** |
| **DB Auth + Query (`LOGIN + NORMAL_QUERY`)** | 16 clients | 325.0 QPS (P50 45.56 ms) | 599.2 QPS (P50 22.74 ms) | **607.8 QPS** (P50 **22.03 ms**) | **1.87× QPS**, P50 **-51.7%** |
| **Short/Long Isolation** (4 saturated CV workers) | 8c `PING` / 4c `QUERY` | `PING` P50 7.18 ms / `QUERY` P50 17.61 ms | `PING` P50 4.53 ms / `QUERY` P50 10.72 ms | `PING` **P50 8.10 ms** (P99 29.5 ms, 777.5 QPS) / `QUERY` **P50 13.65 ms** (P99 22.7 ms, 259.9 QPS) | Short commands stay sub-30 ms P99 under 100% CV saturation |
| **Live 1:N Gallery Search** (50 LFW identities) | 1 client | — | — | **44 / 50 Top-1** (88.0% overall; **44 / 45 = 97.8%** on scorable probes; 1 wrong ID, 5 rejected/unscored; P50 **393.0 ms**, P95 **424.3 ms**) | Real multi-identity 1:N validation |
| **Memory & FD Stability** | Start -> End | RSS 116.5 -> 188.6 MiB, FDs `9 -> 9` | RSS 117.6 -> 186.8 MiB, FDs `9 -> 13` | RSS 117.5 -> **262.3 MiB** (+75.5 MiB for 4 `thread_local` ResNet copies), FDs `9 -> 12` (pooled DB sockets; `verify-vm.sh`: `9 -> 9`) | Zero FD or memory leaks (ASan `detect_leaks=1` PASS) |

![Ubuntu 22.04 Concurrency Stress and Isolation Benchmarks](results/v1.0/chart5_concurrency_stress_bench.png)

## Run locally

The verified setup used Ubuntu 22.04, four virtual CPUs, 8 GB of RAM and MySQL 8.0.28. Run commands as a regular user from the project root. Use an isolated working directory with the dependencies, models and sample inputs below.

<details>
<summary>Prepare a fresh Ubuntu workstation</summary>

Use a C++17 compiler, CMake 3.16+, OpenCV 4, dlib, libcrypt, OpenSSL development headers and libcrypto, Python 3.9+ and MySQL 8 client, server and development files. The local bootstrap script needs both `mysql` and `mysqld` on the executable path.

Download and decompress the [dlib model files](https://github.com/davisking/dlib-models) under `models/` and use the following names.

- `shape_predictor_68_face_landmarks.dat` → `models/shape.dat`
- `dlib_face_recognition_resnet_model_v1.dat` → `models/resnet.dat`
- `shape_predictor_5_face_landmarks.dat` → `models/shape5.dat` for the optional control

For the regression suite, place two distinct photos of one person at `samples/a.jpg` and `samples/a2.jpg`, plus a photo of a different person at `samples/b.jpg`. Each should contain one detectable face. Use images you have permission to process. The original VM already has these fixtures.

</details>

### Build and verify

~~~bash
bash scripts/verify-vm.sh
~~~

This script builds the CMake targets, starts an isolated MySQL instance, exercises the service and closes the test database. Look for `PASS` at the end. The demo database is separate. The regression intentionally triggers MySQL error 1644 to check rollback after publishing a feature file. Run the wrapper rather than calling the destructive fixture tests in isolation.

To run the v1.0 feature checks (schema, `role`, 1,056-byte `feature_blob` parity, SQLi rejection, 15-second token TTL, `--calibrated-cosine`, and `FACE_SERIAL_NET` toggle) against an active local database:

~~~bash
bash scripts/mysql.sh start
source scripts/env.sh
python3 scripts/verify_v10.py
~~~

<details>
<summary>Sanitizer builds and interpretation</summary>

Use separate build directories. The CMake options are `FACE_ASAN` and `FACE_TSAN`. The wrapper accepts the corresponding build names.

~~~bash
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 bash scripts/verify-vm.sh asan
setarch "$(uname -m)" -R bash scripts/verify-vm.sh tsan
~~~

The test VM needed a per-process address layout workaround for [TSan startup](results/v0.9/memory-probe.log). The [unfiltered run](results/v0.9/tsan-gdal-raw.log) reported a GDAL lock-order inversion through `CPLAcquireMutex`. The [single-thread control](results/v0.9/tsan-single-raw.log) also reported it. A [later run](results/v0.9/tsan-tbb-raw.log) reported a race inside libtbb on exit. The [initial attempt to set the thread count to one](results/v0.9/asan-trace.log) left a 792-byte allocation in TBB on this VM. OpenCV now runs with internal parallelism disabled via `cv::setNumThreads(0)`. Leak detection stayed on. The final TSan regression used the following opt-in GDAL suppression. No TBB race was suppressed. The reported pass applies to this configuration only.

~~~bash
TSAN_OPTIONS="suppressions=$PWD/scripts/gdal.tsan:print_suppressions=1:second_deadlock_stack=1:halt_on_error=1" setarch "$(uname -m)" -R bash scripts/verify-vm.sh tsan
~~~

The [archived v0.8](results/guest-v0.8.sha256) and [v0.9](results/guest.sha256) SHA-256 manifests identify those historical inputs; v1.0 sanitizer logs are archived in [results/v1.0/asan.log](results/v1.0/asan.log) and [results/v1.0/tsan.log](results/v1.0/tsan.log). All logs in Git have local paths redacted.

</details>

### Try a check-in

Start the server in one terminal. Wait for `ready` and keep it running.

~~~bash
bash scripts/run.sh server
~~~

In a second terminal, use a new account name and the same demo password when asked.

~~~bash
bash scripts/run.sh ping
bash scripts/run.sh register student samples/a.jpg
bash scripts/run.sh punch student samples/a2.jpg
bash scripts/run.sh punch student samples/b.jpg
bash scripts/run.sh mine student
bash scripts/run.sh scan samples/a2.jpg
source scripts/env.sh
build/face_server --version
build/face_client --version
~~~

The first check-in should succeed. The different-person photo should be rejected without adding a row. The `mine` command lists up to ten recent records for the signed-in user. The final command searches all enrolled users and records a match. Enrolling the same face under multiple accounts makes that search ambiguous.

With a camera attached, replace a photo path with `camera`. Press Space to capture or Esc to cancel. The verified run used image files.

<details>
<summary>Administrator commands and shutdown</summary>

Create an administrator locally while the demo database is running. The example reads the password without adding it to the shell history.

~~~bash
source scripts/env.sh
read -rsp 'Admin demo password ' p
printf '%s\n' "$p" | build/face_server --admin teacher
unset p
bash scripts/run.sh all teacher
# Replace 42 with a record ID from the query before trying this edit.
# bash scripts/run.sh edit teacher 42 '2026-12-24 08:00:00'
~~~

Use Ctrl+C in the server terminal, then run `bash scripts/mysql.sh stop` to shut down the dedicated database.

</details>

**Local use only.** The service binds to loopback. Its private MySQL instance disables TCP and initializes a passwordless local root account. Keep `.state/` private. It contains credentials, database files and face descriptors. The project has no TLS, liveness detection or web gateway. The camera input path has not been verified with physical hardware.

## Reproduce the results

To check the saved scores with the Python standard library, and regenerate the v1.0 ROC/EER/10-fold CV calibration summary (requires NumPy):

~~~bash
python3 scripts/audit_lfw.py results
python3 scripts/test_audit.py
python3 scripts/analyze_lfw6000_roc.py results/lfw6000.csv results/lfw6000_control5.csv .state/lfw6000_roc_eer_summary.json
~~~

To run the live concurrency and 50-identity 1:N LFW gallery benchmark (requires the built server, an active MySQL instance via `scripts/mysql.sh start`, and optional `lfw/` directory for the 1:N gallery):

~~~bash
bash scripts/mysql.sh start
source scripts/env.sh
python3 scripts/stress_bench.py v10 .state/bench_v10.json
~~~

To run inference again, use the [LFW original images](https://huggingface.co/datasets/DerrickUnleashed/LFW) arranged as `lfw/Name/Name_0001.jpg`. The [pair list](results/pairs.txt) comes from [FaceNet](https://github.com/davidsandberg/facenet/blob/master/data/pairs.txt) and was cross-checked with an [independent label file](https://huggingface.co/datasets/marcelohaps/lfw/blob/main/pairs.csv).

~~~bash
source scripts/env.sh
mkdir -p .state
out=$(mktemp -d .state/recheck.XXXXXX)
bash scripts/lfw.sh lfw results/pairs.txt 300 "$out"
python3 scripts/report.py "$out/results.csv" results/pairs.txt
~~~

The argument `300` selects 300 pairs **per class in each fold**. Set it to `15` for the earlier 300-pair experiment. The evaluator calls the same descriptor and comparison functions as the service. It bypasses the network and the attendance database.

<details>
<summary>Inspect individual scores and run the five-point controls</summary>

~~~bash
source scripts/env.sh
build/face_extract samples/a.jpg samples/b.jpg
cmake --build build --target official5
build/official5 samples/a.jpg samples/b.jpg models/shape5.dat
~~~

For the independent benchmark, install the Python bindings for dlib and NumPy in a separate environment. Optional `--cache` files contain biometric descriptors. Keep that directory private and outside the repository. The recorded comparison used dlib 19.24.6 and NumPy 1.26.4. The jitter script expects the upstream test images in `test_images/`.

~~~bash
python3 scripts/lfw_control.py lfw results/pairs.txt models check5.csv --jobs 4
python3 scripts/jitter_control.py test_images models check_jitter.csv
~~~

</details>

## Next steps

- Repeat the full 6,000-pair LFW sweep with per-image face counts to separate `zero_face` vs `multi_face` across all 609 unscored pairs.
- Evaluate approximate nearest-neighbor indexing (e.g., HNSW / Faiss) for 1:N gallery search beyond linear scan at 10k–1M enrolled users.
- Validate physical camera capture, liveness/anti-spoofing, TLS transport, and an optional HTTP/REST gateway layer for production deployments.
