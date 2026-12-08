# TT-5G 在 OMNeT++ / Simu5G / INET 中的实现框架

> 目标：依据《TT-5G: Time-Triggered 5G Deterministic Transmission》，在 OMNeT++、Simu5G 和 INET 中实现时间触发 5G（TT-5G）的时频调度、UL/DL 联合执行、业务流级 RLC 缓冲、TT/Non-TT 资源隔离，以及 D-HARQ、MT-SR 可靠性扩展。
>
> **设计原则**：采用“离线/集中 TT 调度器 + UE/gNB 时间触发 MAC + 流级 RLC + 复用原 NR PHY”的架构。先实现单小区、slot 级 Normal 模式，再扩展复杂机制。
>
> **代码说明**：本文 `Tt*` 类、方法、NED 参数和配置文件均为建议新增的接口与示例，不是 Simu5G 已有 API；需按选定版本的源码核对继承结构、方法签名、参数名称和路径后编译。

---

## 1. 开发环境与版本

| 组件 | 版本建议 | 说明 |
|---|---|---|
| OMNeT++ | 6.3.0 | 沿用当前开发环境 |
| INET | 4.5.4 | 与目标 Simu5G 版本配套；安装前再核对 Release Notes |
| Simu5G | 1.7.0 | 第一版固定源码 tag，避免主线 API 变化 |
| C++ | 项目支持的标准 | 自定义 MAC、RLC、Controller |
| Python | 3.12 | 离线生成/校验调度表、绘图 |

官方资料：

- [Simu5G GitHub](https://github.com/Unipisa/Simu5G)
- [Simu5G Release Notes](https://github.com/Unipisa/Simu5G/blob/master/WHATSNEW.md)
- [Simu5G NED 文档](https://simu5g.org/neddoc/)
- [INET Developer's Guide](https://inet.omnetpp.org/docs/developers-guide/)
- [OMNeT++ Simulation Manual](https://docs.omnetpp.org/manual/)

上下行有各自的频段（FDD）

## 2. 总体系统架构

```text
               TT Controller / Offline Scheduler
          Flow Requirements → SMT/Heuristic → Table
                              │
                   Install / Activate Table
                              │
               ┌──────────────┴──────────────┐
               ▼                             ▼
         Source UE                          gNB
       TT Application                    TT Timetable
            │                                │
       Flow-ID RLC                         RLC/Forwarder
            │                                │
       TT UE MAC (UL)     ─── UL ──▶   TT gNB MAC (UL/DL)
            │                                │
          NR PHY           无线链路        NR PHY
                                             │ DL
                                             ▼
                                       Destination UE
                                    PHY → MAC → RLC → Sink
```

控制器提前确定全部准入 TT Flow 的资源分配和激活时间。UE/gNB 的 MAC 负责在指定时刻执行，普通调度器只能占用 TT 资源之外的剩余 RB。应用按固定周期生成报文，RLC 保持正确 Flow 与数据的映射。

### 2.1 建议功能清单

| 功能 | 对应模块 | 优先级 |
|---|---|---|
| TT Flow 需求、时间表格式 | `TtFlowSpec`, `TtScheduleEntry` | P0 |
| 时间表加载、冲突检查 | `TtScheduleTable` | P0 |
| 统一激活/部署 | `TtController` | P0 |
| 周期性报文生成 | `TtPeriodicUdpApp` | P0 |
| UE UL 时间触发执行 | `TtNrMacUe` | P0 |
| gNB TT 资源保护、DL 发送 | `TtNrMacGnb` | P0 |
| UL/DL 调度器中的 TT 占用 | `TtNrSchedulerGnbUl/Dl` | P0 |
| Flow-ID 定向取包 | `TtNrRlcUmTxEntity` | P1 |
| 收包、时延与抖动统计 | `TtUdpSink`, `TtMetricsCollector` | P1 |
| 预调度重复传输 | `TtReliabilityManager` | P2 |
| 多 BS 冗余副本 | `TtPacketReplicator` | P3 |

## 3. 项目目录

```text
TT5G/
├── src/tt5g/
│   ├── common/
│   │   ├── TtFlowSpec.h
│   │   ├── TtScheduleEntry.h
│   │   └── TtScheduleTable.h/.cc
│   ├── controller/
│   │   └── TtController.ned/.h/.cc
│   ├── application/
│   │   ├── TtPeriodicUdpApp.ned/.h/.cc
│   │   └── TtUdpSink.ned/.h/.cc
│   ├── mac/
│   │   ├── TtNrMacUe.ned/.h/.cc
│   │   ├── TtNrMacGnb.ned/.h/.cc
│   │   ├── TtNrSchedulerGnbUl.h/.cc
│   │   └── TtNrSchedulerGnbDl.h/.cc
│   ├── rlc/
│   │   └── TtNrRlcUmTxEntity.ned/.h/.cc
│   ├── reliability/
│   │   ├── TtReliabilityManager.h/.cc
│   │   └── TtPacketReplicator.h/.cc
│   └── statistics/
│       └── TtMetricsCollector.h/.cc
├── simulations/
│   ├── Tt5gNetwork.ned
│   ├── omnetpp.ini
│   └── schedules/normal.csv
```

---

## 4. 调度表及其数据结构

### 4.1 Flow 需求与调度项

```cpp
struct TtFlowSpec {
    int flowId;
    int sourceUeId;
    int destinationUeId;
    int packetBytes;
    int periodSlots;
    int deadlineSlots;
    double reliabilityTarget;
};

enum class TtDirection { UL, DL };

struct TtScheduleEntry {
    int flowId;
    int ueId;
    int gnbId;
    TtDirection direction;

    int periodSlots;
    int offsetSlot;
    int durationSlots;

    int carrierId;
    int rbStart;
    int rbCount;

    int attemptId = 0; // D-HARQ
    int replicaId = 0; // MT-SR
};
```

- `periodSlots`、`offsetSlot`、`durationSlots` 描述周期内的时间机会。
- `carrierId`、`rbStart`、`rbCount` 描述频域资源。
- `attemptId` 标识同一报文的重复发送；`replicaId` 标识多路径副本。
- CSV 中可使用逻辑 UE/gNB ID，但初始化时应映射到 Simu5G 的 MAC Node ID；不要直接等同 NED 数组下标。

### 4.2 `TtScheduleTable`

```cpp
class TtScheduleTable {
public:
    void loadFromCsv(const std::string& filename);
    bool validate() const;
    bool hasResourceConflict() const;

    std::vector<TtScheduleEntry> getEntries(
        int nodeId, TtDirection direction,
        int64_t absoluteSlot) const;

    bool isReserved(int carrierId,
                    int64_t absoluteSlot,
                    int rbIndex) const;

    void activate(int64_t activationSlot);
    void clear();

private:
    std::vector<TtScheduleEntry> entries_;
};
```

当相对激活时刻的 slot 编号为 `k` 时，若

\[
(k-o_i)\bmod p_i\in [0,s_i)
\]

则此项处于该次周期性资源窗口内。实现时还要处理跨周期窗口、时隙边界、更新版本和重复传输的实例编号。

### 4.3 `normal.csv` 示例

```csv
flowId,ueId,gnbId,direction,periodSlots,offsetSlot,durationSlots,carrierId,rbStart,rbCount,attemptId,replicaId
1,0,1,UL,160,8,1,0,0,16,0,0
1,1,1,DL,160,32,1,0,0,16,0,0
```

说明：SCS=120 kHz 时 1 slot≈0.125 ms，160 slots≈20 ms。示例偏移和 RB 仅用于测试，DL 项应对应正确的目的 UE，并检查 UL 结束、gNB 处理时间及 DL 发送之间的因果顺序。

---

## 5. 必须新增/修改的类与方法

### 5.1 集中式 `TtController`

```cpp
class TtController : public omnetpp::cSimpleModule {
protected:
    void initialize() override;
    void handleMessage(omnetpp::cMessage *msg) override;
    void finish() override;

    void loadFlowRequirements();
    void loadScheduleTable();
    void validateSchedule();
    void installScheduleToNodes();
    void activateSchedule();
    void updateSchedule();
};
```

把外部结果以 CSV 导入，在 OMNeT++ 初始化阶段统一安装至 UE 和 gNB。后续支持运行时重配置时，必须选择共同激活 slot，避免两端处于不同配置版本。

### 5.2 `TtNrMacUe`：UE 定时上行发送

```cpp
class TtNrMacUe : public simu5g::NrMacUe {
protected:
    // 签名需要按具体版本验证
    void handleSelfMessage() override;

    void executeTtUplink(int64_t slot);
    bool hasReadyTtPacket(int flowId) const;
    void requestTtRlcData(const TtScheduleEntry& entry);
    void buildTtMacPdu(const TtScheduleEntry& entry);
    void transmitTtPdu(const TtScheduleEntry& entry);
};
```

每个已有 NR 调度 tick 中：

```text
1. 取得绝对 slot 与当前有效调度表。
2. 查找本 UE 当前 slot 的 TT UL 条目。
3. 对每个条目检查对应 Flow 的 RLC 是否有数据。
4. 若就绪：请求指定数据 → 形成 PDU → 使用指定 RB → PHY 发送。
5. 若未就绪：记录 missed opportunity，不挪用其他 TT 机会。
6. 完成普通流所需的正常 MAC 处理。
```

**关键**：不能只在 gNB 预先计算 RB 而继续依赖每次动态 UL Grant。UE、gNB、资源分配器必须共同知道本周期的配置资源及接收预期。

### 5.3 `TtNrMacGnb`：gNB 的 TT 资源保护与 DL 执行

```cpp
class TtNrMacGnb : public simu5g::NrMacGnb {
protected:
    // 实际入口可能分布在 MAC 父类和 scheduler 中
    void handleSelfMessage() override;

    void reserveTtResources(int64_t slot);
    void executeTtDownlink(int64_t slot);
    void scheduleRemainingResources();
    void verifyUplinkReservation();
    void recordTtStatistics();
};
```

执行步骤：

1. 从 TT 表查询本 slot 的 UL/DL 资源；
2. 先将对应 RB 写入 Simu5G 实际使用的资源分配/占用状态；
3. 按表执行 TT DL，同时准备 TT UL 接收；
4. 原有普通调度器只分配未占用 RB；
5. 将结果通过原有 MAC→PHY 通路发送。

注意：`isReserved()` 只能查询还不够，必须将预留与 Binder/allocator/PHY 的真实资源状态一致化，否则可能产生仿真中未被正确发现的资源碰撞。

### 5.4 UL/DL 调度器接口

```cpp
class TtResourceScheduler {
public:
    void reserveFromTable(int64_t slot);
    bool isAvailable(int carrier, int rb,
                     int64_t slot) const;
    void allocateNonTtResources();
    void commitToSimu5gAllocator();
};
```

`TtNrSchedulerGnbUl/Dl` 应通过现有资源矩阵/allocator 扩展，避免独立维护两套互不一致的 RB 状态。

### 5.5 `TtNrRlcUmTxEntity`：定向取包

论文要求 MAC 在指定时刻取得**指定 Flow** 的数据，而不是从混合 FIFO 中随机取下一包。

```cpp
std::unordered_map<int, std::deque<inet::Packet*>> flowQueues_;

void enqueueTtPacket(int flowId, inet::Packet *pkt);
bool hasTtPacket(int flowId) const;
inet::Packet *dequeueTtPacket(int flowId, int maxBytes);
void handleTtMacSduRequest(int flowId, int requestedBytes);
void discardExpiredPackets();
```

允许同一 RLC 实体维护多条流，采用 `Flow ID → Queue` 索引；扩展 MAC SDU Request，使其指定目标 Flow ID。

处理请求时必须保留 RLC 分段、协议头开销、序列号和所有权语义，不能直接把 UDP 负载当作 MAC 可发送字节数。

### 5.6 应用层和统计模块

`TtPeriodicUdpApp` 负责按 `period` 生成报文，携带 `flowId`、`seqNo`、`generationTime`、`deadline`；`TtUdpSink` 记录收包时间、按流的端到端延时、截止时间满足情况和副本去重。

`TtMetricsCollector` 建议记录：

| 指标 | 计算/含义 |
|---|---|
| `ttScheduledTime` | TT 表计划的 MAC 发送时间 |
| `actualMacTxTime` | 实际 MAC→PHY 时间 |
| `schedulingDeviation` | 实际 MAC 时间减计划时间 |
| `e2eLatency` | 目的应用收包时间减源应用生成时间 |
| `e2eJitter` | 同一流最大延时减最小延时 |
| `deadlineSatisfaction` | deadline 内成功到达比例 |
| `reliability` | 按约定统计窗口成功交付比例 |
| `missedOpportunity` | 报文未在预留时刻就绪次数 |
| `rbUtilization` | 实际使用 RB / 可用 RB |
| `scheduleConflict` | 冲突的时频资源数量 |

要分开统计三种失败：**报文未就绪、PHY 译码失败、成功到达但超时**。

---

## 6. Simu5G 原有模块中应先阅读的类

| Simu5G 类/模块 | 关注点 |
|---|---|
| `NrNicUe` / `NrNicEnb` | NR 终端及基站网络接口的 NED 子模块结构 |
| `NrMacUe` / `NrMacGnb` | UL Grant、收发队列、HARQ 处理和调度入口 |
| `LteMacBase` | 每 TTI 的定时入口、自消息处理 |
| `NrSchedulerGnbUl` | 基站 UL 调度和 RB 分配 |
| `LteSchedulerEnbDl` | DL 调度路径 |
| `NrRlcUmTxEntity` | RLC UM 发送缓冲及数据处理 |
| `RlcUmTxEntityBase` | MAC SDU 请求、分段 |
| `BearerManagement` | QFI/DRB/PDCP/RLC 实体的创建与映射 |
| `Binder` | 节点信息、无线资源占用、干扰相关维护 |
| `CarrierAggregation` | 载波、numerology、可用 RB 配置 |

**建议先追踪真实报文**：Application → UDP/IP → PDCP → RLC → UE MAC → PHY → gNB MAC，然后再追踪下行路径，确认哪些扩展点实际上是 `virtual`，哪些由自消息或调度器触发。

---

## 7. NED 实现示例

### 7.1 网络模块

优先复用 Simu5G 的 `SingleCell_Standalone`。下面的父网络及包名是示意，实际需核对目标版本 NED 文件；若不能继承，复制官方单小区网络后直接添加 Controller。

```ned
package tt5g.simulations;

import simu5g.simulations.nr.networks.SingleCell_Standalone;
import tt5g.controller.TtController;

network Tt5gNetwork extends SingleCell_Standalone
{
    parameters:
        numUe = default(2);
    submodules:
        ttController: TtController {
            @display("p=120,220;i=block/cogwheel");
        }
}
```

### 7.2 MAC 类型替换

```ned
package tt5g.mac;
import simu5g.stack.mac.NrMacUe;

module TtNrMacUe extends NrMacUe
{
    parameters:
        @class(TtNrMacUe);
        bool enableTt = default(true);
        string ttScheduleFile = default("");
}
```

```ned
package tt5g.mac;
import simu5g.stack.mac.NrMacGnb;

module TtNrMacGnb extends NrMacGnb
{
    parameters:
        @class(TtNrMacGnb);
        bool enableTt = default(true);
        string ttScheduleFile = default("");
}
```

应核对父类实际 `simple/module` 类型、门、参数和 `@class` 注册规则。INI 中 UE 和 gNB 的子模块路径通常不同，不能混用。

---

## 8. `omnetpp.ini` 设计

以下配置为**自定义模块已经实现后**的 Normal 模式模板。具体参数名和路径必须根据安装版本源码校验，不能假定复制后直接运行。

```ini
[General]
network = tt5g.simulations.Tt5gNetwork
sim-time-limit = 2s
warmup-period = 0.1s
seed-set = 42

# Topology
*.numUe = 2
*.numBgCells = 0
*.gnb.mobility.initialX = 500m
*.gnb.mobility.initialY = 500m
*.ue[0].mobility.initialX = 490m
*.ue[0].mobility.initialY = 500m
*.ue[1].mobility.initialX = 510m
*.ue[1].mobility.initialY = 500m

# Node IDs: examples; replace with values from source NED
*.ue[*].servingNodeId = 0
*.ue[*].nrServingNodeId = 1

# Carrier
*.carrierAggregation.numComponentCarriers = 1
*.carrierAggregation.componentCarrier[0].carrierFrequency = 28GHz
*.carrierAggregation.componentCarrier[0].numBands = 264
*.carrierAggregation.componentCarrier[0].numerologyIndex = 3
*.carrierAggregation.componentCarrier[0].useTdd = false

# Custom TT controller
*.ttController.scheduleFile = "schedules/normal.csv"
*.ttController.enableTt = true

# Replace MAC types (check real module paths)
*.gnb.cellularNic.mac.typename = "TtNrMacGnb"
*.ue[*].cellularNic.nrMac.typename = "TtNrMacUe"
*.gnb.cellularNic.mac.enableTt = true
*.ue[*].cellularNic.nrMac.enableTt = true

# Custom applications
*.ue[0].numApps = 1
*.ue[0].app[0].typename = "TtPeriodicUdpApp"
*.ue[0].app[0].flowId = 1
*.ue[0].app[0].period = 20ms
*.ue[0].app[0].payloadBytes = 40
*.ue[0].app[0].deadline = 10ms
*.ue[0].app[0].startTime = 0.5ms
*.ue[0].app[0].destAddress = "ue[1]"
*.ue[0].app[0].destPort = 1000

*.ue[1].numApps = 1
*.ue[1].app[0].typename = "TtUdpSink"
*.ue[1].app[0].localPort = 1000

**.scalar-recording = true
**.vector-recording = true
```

建议为基线使用多组 Config：

```ini
[Config Normal]
description = "TT-5G without redundancy"

[Config Dynamic]
description = "Original dynamic scheduling"
*.gnb.cellularNic.mac.typename = "NrMacGnb"
*.ue[*].cellularNic.nrMac.typename = "NrMacUe"
*.ttController.enableTt = false

[Config DHarq]
extends = Normal
description = "TT-5G D-HARQ; configure repetition resources"

[Config MtSr]
extends = Normal
description = "TT-5G MT-SR; requires multicell topology"
```

仅添加 `Config` 不会自动实现 D-HARQ 或 MT-SR；这些模式需要额外的模块和配置。所有基线应保持同样的业务生成、拓扑、信道与随机种子。



## 9. D-HARQ 扩展

对同一业务流的同一报文预配置多个发送机会：

```text
Flow 1, packet #10:
  attempt 0 -> slot 8,  RB 0-15
  attempt 1 -> slot 10, RB 0-15
  attempt 2 -> slot 12, RB 0-15
  attempt 3 -> slot 14, RB 0-15
```

```cpp
class TtReliabilityManager {
public:
    int computeRequiredAttempts(double target, double linkSuccess);
    void configureRepetitions(int flowId, int attempts);
    void bindRepetitionSchedule(int flowId);
};
```

设计重点：

- 根据可靠性要求计算/选择尝试次数；
- 将所有重复实例一起纳入资源冲突检查；
- 使用既有 MAC/HARQ 接收、译码和软合并路径，保留同一 TB 的尝试关联；
- 记录首次成功译码的时刻，与最后预留时刻区分。

**不能**只复制 UDP 包数次就称为 D-HARQ：那会绕过 HARQ 语义和合并收益。

## 10. MT-SR 扩展

建议从 Simu5G 多小区示例出发，让同一报文有多个真实 BS 无线路径，而不是简单增加多个 UDP 副本。

```cpp
class TtPacketReplicator {
public:
    void createReplicas(int flowId, int seqNo);
    void assignReplicaToPath(int replicaId, int gnbId);
    void scheduleReplica(int replicaId);
    void selectFirstSuccessfulCopy();
};
```

接收端可维护：

```cpp
std::set<std::pair<int,int>> deliveredPackets;
```

通过 `(flowId, seqNo)` 去重。应正确建模多个 BS 的发送时刻、独立频域资源、干扰、处理时间，以及多个副本到目的 UE 的时间约束。

---

## 11. 端到端路径与模型差异

UL 结束与 DL 开始之间有基站处理时延下界：

\[
t^{DL}_{start}\ge t^{UL}_{end}+D_{gNB}^{proc}.
\]

然而 Simu5G 的 `SingleCell_Standalone` 可能通过 UPF/IP 网络转发 UE-to-UE 流量，而不直接在 gNB 将 UL 包交给 DL RLC。

添加 gNB 侧转发适配器，控制处理时延，让 UL 数据进入 DL 计划队列。便于严格复现模型。



```
simulations
|_ Configure
   |_flow100
     |_both.csv
     |_dharq.csv
     |_flow.csv
     |_mtsr.csv
     |_normal.csv
     |_omnetpp.ini
   |_flow200
     ...
   |_flow300
   ...
```

