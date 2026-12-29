# Design and Implementation of a Facial Recognition Attendance System on Linux with epoll-Based I/O Multiplexing and a Worker Thread Pool

**C++17 client–server architecture · Nonblocking TCP · Worker thread pool · OpenCV · dlib · MySQL**

**[Versions](versions/)** · [Slide view](docs/milestones.svg) · [v0.1](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.1) · [v0.2](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.2) · [v0.3](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.3) · [v0.4](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.4) · [v0.5](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.5) · [v0.6](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.6) · [v0.7](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.7) · [v0.8](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.8) · [v0.9](https://github.com/xiaopo290-del/linux-cpp-epoll-face-recognition-attendance-system/tree/v0.9)

The server uses `epoll` to monitor multiple TCP connections. When a client sends only part of a message, the event loop saves those bytes and continues serving other clients. Once a photo upload is complete, the server passes it to a worker through a bounded queue.

OpenCV and dlib turn each face into a 128-dimensional descriptor. The server verifies a claimed identity (1:1) or searches enrolled users (1:N), then records successful check-ins in MySQL. The project includes concurrency regression tests and a 6,000-pair LFW verification benchmark.

[Version history](#version-history) · [How it works](#how-it-works) · [Benchmark](#benchmark) · [Run locally](#run-locally) · [Reproduce the results](#reproduce-the-results)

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
        G9["GAIN<br/>Bounded I/O and jobs"]:::gain -.- V9(["v0.9<br/>Service reliability"]):::latest -.- R9["LIMIT<br/>One scan at a time"]:::risk
    end
    style S9 fill:#0B1425,stroke:#284966,stroke-width:1px
    S1 --> S2 --> S3 --> S4 --> S5 --> S6 --> S7 --> S8 --> S9
    linkStyle 18,19,20,21,22,23,24,25 stroke:#299DC9,stroke-width:3px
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

## How it works

1. **Receive.** The local client requests an upload token and returns it on the same connection. It sends up to 1,000 bytes per frame, with a 4 MiB limit per image. The event loop closes stalled requests after 20 seconds without progress and limits total pending time to 120 seconds. It watches up to 256 pending connections. Partial replies resume on EPOLLOUT. Workers have a five-second write deadline.
2. **Align.** Only JPEG and PNG inputs up to 8,192 pixels per side and 16 million pixels total pass the header check. OpenCV decodes the image and limits its longest side to 900 pixels. dlib detects faces on an equalized grayscale image. With exactly one detection, the predictor locates 68 landmarks on the color image and aligns a 150 × 150 face crop.
3. **Match.** The model extracts a 128-dimensional descriptor. A 1:1 check compares it with the signed-in user's descriptor. A 1:N search checks every enrolled descriptor and takes the closest match. Both use a maximum Euclidean distance of 0.6 by default.
4. **Record.** A successful match creates one attendance row. MySQL stores the user, timestamps and feature paths. The server reloads the local feature files at startup and skips missing or malformed entries with a warning. A failed enrollment rolls back its temporary file or published feature. After an uncertain commit, verify the database row before removing the file.

**Concurrency.** Each of the two pools has two workers and a 32-job queue. The control pool checks credentials and performs database queries. The image pool handles completed uploads. Only one anonymous 1:N scan may be queued or running at a time, leaving capacity for authenticated check-ins and enrollment. A busy scan must be retried. OpenCV runs image operations serially within each application worker.

**Verification.** See the [v0.9 regression](results/v0.9/regression.log), [ASan run](results/v0.9/asan.log) and [TSan run](results/v0.9/tsan.log). The test suite includes a 42-upload burst, stalled clients, a database rollback after file publication and a same-name registration race.

## Benchmark

**v0.9 rerun.** The [new 300-pair sample](results/v0.9/lfw300.csv) uses exactly the v0.8 sample indices. All 300 decisions and all 270 measured distances matched the earlier sample. Of the 30 unscored pairs, 10 had a missing detection and 20 had multiple detections without a missing detection. Each row includes the number of detected faces on both sides. If either side has no detection, the pair is classified as `zero_face`. Otherwise an ambiguous pair is classified as `multi_face`. The v0.8 full run below retains its original combined status. The earlier OpenBLAS check validated a package. The executable [linked to the original BLAS library](results/v0.9/regression.log).

The v0.8 [C++ run](results/lfw6000.csv) on Labeled Faces in the Wild (LFW) covers 10 folds, 3,000 same-person pairs and 3,000 different-person pairs. These pairs use 7,701 distinct photos of 4,281 people. The threshold stayed fixed throughout the test.

~~~text
6,000 attempted pairs
├── 5,391 scored                                         89.85% coverage
│   ├── 5,335 correct                         98.96% of the scored pairs
│   │   ├── 2,631 same-person matches
│   │   └── 2,704 different-person rejections
│   └──    56 incorrect
│       ├──    16 false accepts                   0.59% of scored negatives
│       └──    40 false rejections                1.50% of scored positives
└──   609 unscored
    ├──   329 same-person pairs
    └──   280 different-person pairs
~~~

**Across all attempts, 5,335 of 6,000 pairs received a correct decision (88.92%).** The largest source of lost decisions was the single-face requirement. Unscored pairs are counted separately from classification errors.

- **Threshold choice.** The minimum measured cosine similarity was about 0.7171. Applying the alternative rule `cosine > 0.6` accepted all 2,720 scored different-person pairs. Keep `--pdf-cosine` for controlled comparisons only.
- **Independent check.** The [five-point Python control](results/lfw6000_control5.csv) scored 5,233 pairs at 98.78% accuracy. On the 5,112 pairs both pipelines could score, their decisions agreed 5,079 times. They also made 37 of the same mistakes.
- **Published reference.** [dlib](https://dlib.net/face_recognition.py.html) reports 99.13% without repeated jitter, 99.3% with 10 jitters and 99.38% with 100. Different preprocessing and the exclusion of unscored pairs prevent a direct comparison. The [jitter checks](results/control_jitter.csv) covered only four [upstream test images](https://github.com/ageitgey/face_recognition/tree/master/tests/test_images).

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

The archived [v0.8 file hashes](results/guest-v0.8.sha256) and [v0.9 file hashes](results/guest.sha256) identify the respective inputs. Logs in Git have local paths redacted.

</details>

### Try a check-in

Start the server in one terminal. Wait for `ready` and keep it running.

~~~bash
bash scripts/run.sh server
~~~

In a second terminal, use a new account name and the same demo password at each prompt.

~~~bash
bash scripts/run.sh ping
bash scripts/run.sh register student samples/a.jpg
bash scripts/run.sh punch student samples/a2.jpg
bash scripts/run.sh punch student samples/b.jpg
bash scripts/run.sh mine student
bash scripts/run.sh scan samples/a2.jpg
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

To check the saved scores with the Python standard library, run the following commands. The audit writes to `results/audit-v09/` by default. Compare it with the [archived metrics](results/metrics.json).

~~~bash
python3 scripts/audit_lfw.py results
python3 scripts/test_audit.py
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

- Repeat the full 6,000-pair experiment with per-image counts to classify the 609 unscored pairs.
- Measure the effect of write backpressure on latency under sustained load.
- Measure 1:N performance as the gallery grows and validate the camera path with consenting participants.
