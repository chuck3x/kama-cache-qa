# kama-cache-qa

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

## 实测结果（待推送 GitHub Actions 后填入真实数据）

> 下面表格将在首次 CI 运行完成后用 `$GITHUB_STEP_SUMMARY` 中的真实输出替换，禁止提前编造。

- GoogleTest 用例通过数：`[待实测]`（ASan/UBSan & TSan）
- Pytest 接口/健壮性用例通过数：`[待实测]`
- Locust 压测 RPS / P95 / P99 / 错误率：`[待实测]`
- `cache_bench` 命中率与分片吞吐对比：`[待实测]`
