# kama-cache-qa

[![CI - Build, Sanitizers, QA & Load Test](https://github.com/chuck3x/kama-cache-qa/actions/workflows/ci.yml/badge.svg)](https://github.com/chuck3x/kama-cache-qa/actions/runs/52475793358)

> 面向后端与测试开发的闭环实战项目：**现代 C++17 高并发分片缓存服务（LRU / LFU / ARC + TTL）** + **全链路自动化测试与 CI/CD 体系（GoogleTest + ASan/UBSan/TSan + Pytest + Allure + Locust + GitHub Actions）**。
>
> 设计参考：[youngyangyang04/KamaCache](https://github.com/youngyangyang04/KamaCache) 的多策略缓存与分片并发思路；本仓库代码独立实现，扩展了 TTL 过期清理、零依赖 HTTP/1.1 服务、基准评测工具与多层自动化质量保障闭环。

---

## 系统架构

```mermaid
flowchart LR
    Client["客户端 / Pytest / Locust"] --> Server["HttpServer (线程池 + 有界队列 + 超时保护)"]
    Server --> Proto["http_protocol (严格解析 / URL 解码 / JSON 转义)"]
    Proto --> Cache["ShardedCache (N 分片互斥锁 + 统计指标)"]
    Cache --> Policy["ICachePolicy: LRU | LFU | ARC + TTL"]
    CI["GitHub Actions CI"] --> GTest["GTest + ASan/UBSan + TSan"]
    CI --> Bench["cache_bench (命中率 & 分片吞吐)"]
    CI --> QA["Pytest + Allure + Locust 无头压测"]
```

---

## 核心特性

### 1. C++17 缓存服务层
- **三种淘汰策略（统一 `ICachePolicy` 接口）**：
  - `LRU`：双向链表 + 哈希表，`O(1)` 读写与淘汰。
  - `LFU`：频次桶链表 + 哈希表，`O(1)` 访问；同频次按 LRU 淘汰。
  - `ARC`：自适应维护 `T1/T2` 驻留队列与 `B1/B2` 幽灵队列及目标参数 `p`，兼顾近期性与频次，具备顺序扫描抗污染能力。
- **TTL 过期**：支持按 Key 设置 `ttl_ms`，读写路径惰性过期 + `/admin/purge` 主动清理。
- **分片并发**：`ShardedCache` 将键哈希到 `N` 个独立 `std::mutex` 分片，降低高并发锁竞争；统一汇总 `hits / misses / hit_rate / puts / evictions / expirations / removes`。
- **零外部依赖 HTTP/1.1 服务**：严格解析请求行、头部与 `Content-Length`，支持有界队列过载保护（`503`）、请求体上限（`413`）、超时控制与 `SIGINT/SIGTERM` 优雅停机。

### 2. 全链路自动化测试与 CI/CD
- **白盒与稳定性（C++）**：`GoogleTest` 覆盖容量 `0/1`、覆盖写、淘汰顺序、ARC 抗扫描、TTL 过期、协议畸形/半包/超大包、并发读写压测；接入 **ASan/UBSan** 与 **TSan**。
- **黑盒接口回归（Python）**：`Pytest + Requests + YAML 数据驱动 + JSON Schema 校验 + Allure 报告`；含原始 TCP Socket 畸形报文测试与 8 线程并发客户端验证。
- **性能基准与压测**：
  - `cache_bench`：确定性种子对比 LRU/LFU/ARC 在 Uniform / Zipf / Hot-Set + Scan 负载下的命中率，及 `1/4/8/16` 分片吞吐量。
  - `Locust`：复用统一路径编码器 `encode_cache_path`，模拟混合读写并发压测并输出 CSV 统计。
- **CI 流水线**：`.github/workflows/ci.yml` 自动完成 GCC 严格编译（`-Wall -Wextra -Werror -Wpedantic`）、ASan/UBSan、TSan、基准评测、端到端 Pytest 与 Locust 压测并归档报告。

---

## REST API 一览

| 方法与路径 | 说明 | 关键返回码 |
| :--- | :--- | :--- |
| `GET /health` | 健康检查与当前策略/容量/分片信息 | `200` / `405` |
| `GET /metrics` | 命中率、条目数、淘汰/过期等统计指标 | `200` / `405` |
| `PUT /cache/{key}?ttl_ms=0` | 写入或覆盖键值对（Body 为值，`ttl_ms=0` 表示永不过期） | `200` / `400` / `413` |
| `GET /cache/{key}` | 查询键对应值 | `200` / `404` |
| `DELETE /cache/{key}` | 删除指定键 | `200` / `404` |
| `POST /admin/purge` | 主动清理所有已过期键 | `200` / `405` |
| `POST /admin/clear` | 清空缓存并重置统计计数 | `200` / `405` |

---

## 快速运行（Linux / WSL2 / Docker）

```bash
# 1. 编译与运行 C++ 单元测试（开启 ASan + UBSan）
cmake -B build-asan -DCMAKE_BUILD_TYPE=RelWithDebInfo -DENABLE_ASAN=ON -DBUILD_TESTING=ON
cmake --build build-asan -j$(nproc)
ctest --test-dir build-asan --output-on-failure

# 2. Release 编译并运行基准评测
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build build-rel -j$(nproc)
./build-rel/cache_bench

# 3. 启动服务
./build-rel/cache_server --host 127.0.0.1 --port 8080 --policy arc --capacity 2000 --shards 8 --threads 4

# 4. 另开终端运行 Pytest & Locust
cd qa
pip install -r requirements.txt
python -m pytest --alluredir=reports/allure-results
python -m locust -f perf/locustfile.py --host=http://127.0.0.1:8080 -u 20 -r 5 -t 15s --headless --csv=reports/locust
```

### Docker 构建与运行
```bash
docker build -t kama-cache-qa:latest .
docker run --rm -p 8080:8080 kama-cache-qa:latest
```

---

## 实测结果（GitHub Actions `ubuntu-latest` 实测）

> 数据来源：[Actions Run #52475793358](https://github.com/chuck3x/kama-cache-qa/actions/runs/52475793358)（Commit `a891266`，3 个 Job 全部绿灯，总耗时 `2m 30s`）。

### 1. 测试与 Sanitizer 检查
- **C++ GoogleTest + ASan / UBSan / LSan**：`12/12` 通过（`0.71s`，开启 `detect_leaks=1` 与 `-Wall -Wextra -Werror -Wpedantic`，0 告警 / 0 泄漏 / 0 未定义行为）。
- **C++ GoogleTest + TSan**：`12/12` 通过（`0.61s`，0 数据竞争）。
- **Pytest 接口与健壮性回归**：`21/21` 通过（`1.08s`），已归档 `qa-reports` Artifact（含 Allure 原始结果、JUnit XML、Locust CSV 与 `server.log`，共 69 个文件 / 36.7 KB）。

### 2. 淘汰策略命中率对比（`capacity=200`, `ops=100,000`）

| Policy | Uniform (%) | Zipf alpha=1.1 (%) | Hot-Set + Scan (%) |
| :--- | :---: | :---: | :---: |
| `lru` | 19.95 | 77.32 | 59.88 |
| `lfu` | 20.31 | **81.64** (+4.32pp) | 74.81 (+14.93pp) |
| `arc` | 20.00 | 80.12 (+2.80pp) | **74.82** (+14.94pp) |

### 3. 分片并发吞吐对比（Sharded LRU，`capacity=4096`, `threads=4`, 80% GET / 20% PUT）

| Shards | Throughput (ops/sec) | 相对单锁加速比 |
| :---: | :---: | :---: |
| 1 | 4,207,064 | 1.00× |
| 4 | 7,502,544 | 1.78× |
| 8 | 10,985,562 | 2.61× |
| 16 | **15,230,109** | **3.62×** |

### 4. Locust 混合读写压测（`-u 20 -r 5 -t 15s`, `wait_time=10–50ms`）

| 接口 | 请求数 | 失败数 | 吞吐 (req/s) | Avg (ms) | P50 (ms) | P95 (ms) | P99 (ms) | Max (ms) |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| `PUT /cache/[key] (warm)` | 400 | 0 | 27.19 | 2.94 | 3 | 5 | 6 | 7.46 |
| `GET /cache/[key] GET` | 5,907 | 0 | 401.53 | 0.93 | 1 | 2 | 3 | 16.62 |
| `PUT /cache/[key] PUT` | 1,667 | 0 | 113.32 | 0.94 | 1 | 2 | 3 | 5.68 |
| `GET /metrics GET` | 812 | 0 | 55.20 | 0.97 | 1 | 2 | 3 | 6.01 |
| **Aggregated** | **8,786** | **0 (0.00%)** | **597.24** | **1.03** | **1** | **2** | **4** | **16.62** |

> 注：该压测配置了 20 并发虚拟用户与 10–50ms 思考时间，用于验证服务在持续混合负载下的零失败率与毫秒级尾延迟，非无思考时间的极限打满 RPS。
