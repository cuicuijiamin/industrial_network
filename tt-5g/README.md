# TT-5G 仿真

在 Simu5G 1.7.0 和 INET 4.5.4 上实现 NR FDD 时间触发传输。示例包含两条共用源、目的 UE 的周期业务，每条流使用独立的 QFI、DRB 和原生 NR UM RLC 队列。

| 配置 | 运行方式 |
| --- | --- |
| `Normal` | UE 按表自主发送 UL，gNB 按表发送 DL。普通调度器使用原生分配器中的剩余 RB。 |
| `Dynamic` | 使用原生动态 UL/DL 调度。与 Normal 共用业务、无线模型、随机种子和 gNB 本地转发时延。 |
| `DHarq` | 同一 MAC 传输块按表发送多次。收端把首次成功译码的版本交给 RLC。 |
| `MtSr` | 两个实际 gNB 分别承载 UL/DL 无线路径，DL 同 slot 发送。目的端按 `(flowId, sequence)` 选收。 |
| `Both` | 两条 MT-SR 路径各自在 UL/DL 使用 D-HARQ，目的端选收并去重。示例中每条路径的每个方向均预留两次传输。 |

## 构建和运行

在 OMNeT++ 环境 shell 中执行。Windows 可以从 OMNeT++ 的 `mingwenv.cmd` 打开该 shell。先用同一个 OMNeT++ 安装编译工作区的 INET 和 Simu5G release 库。Simu5G 1.7.0 上游以 OMNeT++ 6.3 为测试基准，本工作区已在可用的 Windows OMNeT++ 6.0.3 上从源码构建并运行。

```sh
cd /e/net/SIM_OMNET/test-tt5g/tt-5g
make makefiles
make MODE=release -j8
sh simulations/run -c Normal
sh simulations/run -c Dynamic
sh simulations/run -c DHarq
sh simulations/run -c MtSr
sh simulations/run -c Both
```

`INET_ROOT` 和 `SIMU5G_ROOT` 默认指向工作区相邻的 `inet` 和 `simu5G` 目录。使用其它位置时，在构建和运行前将它们设为对应的绝对路径。IDE 中使用项目引用链接 INET 和 Simu5G。运行配置应使用 `simulations` 作为工作目录，并将 Simu5G 的 `simulations` 目录加入 NED 路径。

Windows 脚本默认加载三个项目各自 `src` 下编译好的动态库。从项目根目录用 PowerShell 直接运行。

```powershell
.\simulations\run.ps1 -Config Normal -OmnetRoot D:\omnet
```

## 业务和时隙表

- `simulations/schedules/flows.csv` 定义 Flow ID、逻辑源和目的 UE、DRB、UDP 负载字节数、生成偏移、周期、截止时间和可靠性目标。示例的静态承载映射使用 `DSCP = QFI = DRB ID`，普通业务采用默认 DRB。增删业务时同步维护 INI 中的应用实例和专用 DRB。
- `simulations/schedules/{normal,dharq,mtsr,both}.csv` 定义上下行时频分配。控制器启动时校验周期冲突、时频边界、发送顺序、处理时延、截止时间和实际 UE 附着。RB 编号对应 Simu5G logical band 编号，每个 band 对应一个 RB。UL 和 DL 有独立的 FDD 资源。
- 本地转发在 gNB 的 IP/蜂窝栈接口重入下行 SDAP，经过下行 PDCP、RLC、MAC 和 PHY。默认处理时延为 4 个 slot，调度校验另外预留 PHY 和事件顺序所需的时隙。普通 UL 分配器提前两 slot 为 TT 保留 band，以匹配原生 Grant 的传输时序。
- 每次已就绪传输按 AMC 字节容量检查 RLC PDU，计入 RLC 和 MAC 头。在容量不足时记录 `insufficientTbs`，过期数据到下次查询或入队时从该流的缓冲清除。

可以直接导入外部调度器输出，也可以用确定性的首次适配启发式生成表。

### 批量导入调度器 CSV

从 `tt-5g` 目录运行 `python tools/GenerateConfig.py`。脚本按流数查找 `log/flow<N>Normal.csv`、`flow<N>DHarq.csv`、`flow<N>MtSr.csv`、`flow<N>Both.csv`，在 `simulations/Configure/flow<N>/` 生成 `flow.csv`、四张模式调度表和一份 `omnetpp.ini`。`--log-dir` 和 `--output-dir` 可指定批量输入目录和输出根目录。

```powershell
python tools/GenerateConfig.py
.\simulations\run.ps1 -Config Both -LibraryDirectory ..\.tt5g-build -SimulationOptions @('-f', 'Configure/flow100/omnetpp.ini')
```

生成的 `omnetpp.ini` 提供 `Normal`、`DHarq`、`MtSr` 和 `Both`，均采用 InF-DL 工厂信道。每个模式启用该表中有预约的流，并在首个主路径 UL slot 发包。共用的 `flow.csv` 保存各模式一致的业务参数。CSV 路径相对 `omnetpp.ini` 解析，可以直接在 IDE 中运行批量配置目录里的 INI，也可以从 `simulations` 目录用 `-f` 加载。

批量配置还提供 `Dynamic`，继承 `Normal` 的业务、拓扑和信道配置，使用 Simu5G 原生 NR MAC、UM RLC 和上下行 MAXCI 动态调度。它关闭 TT 资源预约，保留相同的 gNB 本地转发处理时延和 `maxHarqRtx = 0`。控制器仍读取 `normal.csv`，用于业务筛选、生成偏移和拓扑校验。上下行调度策略可通过 `*.gnb.cellularNic.mac.schedulingDisciplineUl/Dl` 设置为 `PF` 或 `DRR`。端到端指标仍由 `ttController` 记录。

可直接选择 `Dynamic_MAXCI`、`Dynamic_PF`、`Dynamic_DRR` 和 `Dynamic_MAXCI_MB` 比较动态策略。这些配置继承 `Dynamic`，上下行统一使用对应策略。`Dynamic` 和 `Dynamic_MAXCI` 使用同一策略；PF 的平滑参数 `pfAlpha` 沿用 Simu5G 默认值 0.95。每个配置分别输出以配置名命名的结果文件。

264 个 FDD RB 分为两个方向。输入 UL 使用 `0–131`，输入 DL 使用 `132–263`。双路径模式中，第二条路径的每个 slot 和尝试号与第一条一致，原始频域 RB 加 66。若 CSV 已有 `secondary_*` 列，脚本会校验其与该规则完全一致。输出的 DL RB 从 132 开始归一化到 `0–131`，因此两条路径的 DL 仍相差 66。同一流的两个副本共享源 UE 和目的 UE 的编号，分别用 `gnbId=1, replicaId=0` 和 `gnbId=2, replicaId=1` 指定路径。旧版使用偏移 UE 编号生成的双路径表需要重新生成。

跨 slot 的预约保留在 CSV 中。若同一个 D-HARQ burst 的两次尝试在不同时隙切分 RB，仿真器按两次尝试共同的边界拆分成对应的传输块，并在重传时复用各块。表中的 `attemptId` 表示第几次尝试。

### 单文件导入

`tools/GenerateConfig.py` 接收 Heuristic 单小区 Normal 输出的 CSV。输出目录包含 `omnetpp.ini`、`flows.csv` 和 `schedule.csv`。在 PowerShell 中从 `tt-5g` 执行。

```powershell
python tools/GenerateConfig.py 'path/to/Result_Normal.csv' --output-dir simulations/generated/custom
.\simulations\run.ps1 -Config ImportedNormal -LibraryDirectory ..\.tt5g-build -SimulationOptions @('-f', 'generated/custom/omnetpp.ini')
```

省略 `--output-dir` 时，输出到 `simulations/generated/<输入文件名>`。`ImportedNormal` 使用室内工厂信道。源、目的 UE 保留原有编号。时隙、周期和截止时间沿用输入的 TTI 数值，每流在首个 UL slot 生成报文。默认采用总计 264 个 FDD RB，UL 频段 `0–131` 和 DL 频段 `132–263` 各映射为本方向的 `0–131`。每个 slot 内的 RB 需要连续。跨 slot 的分配保留为多条预约，按 RB 份额分段并通过 NR UM 重组。

输入的 `packet_size` 是所需 RB 数。默认按每单位 40 字节换算 UDP 负载，可用 `--bytes-per-rb` 修改。生成器默认使用 numerology 3 和 1 slot 的 gNB 本地处理时延，分别可用 `--numerology` 和 `--processing-slots` 修改。UE 位置采用以 gNB 为中心的 10 米环形布局。DRB 按 UE 分配，端点互不重叠的流可复用编号。HARQ 进程数按各 UE 在反馈往返期间的预约数上界配置。

### 室内工厂信道

`InFactoryChannelModel` 在 gNB 和 NR UE 上使用 InF-DL 的路径损耗、距离相关 LOS 概率和对数正态阴影衰落。InF-DL 对应设备密集、天线低于主要遮挡物的室内厂房。INI 默认用 `factoryClutterDensity = 0.6`、`factoryClutterSize = 2m`，gNB 和 UE 天线分别高 3 m 和 1.5 m。模型沿用 Simu5G 的小尺度衰落、链路预算以及 SINR 到 BLER 的映射。 [3GPP TR 38.901 V18.0.0](https://www.etsi.org/deliver/etsi_tr/138900_138999/138901/18.00.00_60/tr_138901v180000p.pdf)

主配置 `simulations/omnetpp.ini` 中的 `Normal`、`Dynamic`、`DHarq`、`MtSr`、`Both` 和 `NormalMixed` 都使用工厂信道。理想信道和故障注入配置位于 `tests/omnetpp-regression.ini`。

## 验证和统计

```sh
python tests/test_generate_config.py
for c in Normal Dynamic DHarq MtSr Both NormalMixed; do
    sh simulations/run -c "$c" --sim-time-limit=0.4s || exit
done
for c in NormalIdeal DynamicIdeal DHarqIdeal MtSrIdeal MtSrPrimaryOutage; do
    sh simulations/run -f ../tests/omnetpp-regression.ini -c "$c" --sim-time-limit=0.4s || exit
done
```

控制器输出按流、方向和副本统计。向量包含计划时间、实际 MAC→PHY 时间、时序偏差、首次成功译码时间和端到端时延。标量分别记录未就绪、容量不足、HARQ 忙、译码失败、超时和收到的重复包。`rbUtilization` 以相关小区的可用 RB 为分母，`reservationUtilization` 以该流预约的 RB 为分母。可靠性及截止满足比例使用仿真结束时截止时间已到的报文作分母。

无损回归中，Normal 两条流的时延分别为 3.75 ms、4.00 ms，TT MAC 发送时序偏差为 0。混合业务回归覆盖普通数据与 TT 数据同一 slot 发送的双向场景。DHarqIdeal 强制首传失败、第二次译码成功，MtSrPrimaryOutage 强制主小区 UL 失效。

## 建模边界

- D-HARQ 保留同一 MAC 传输块及尝试编号，通过原生 NR PHY 和信道模型使用其 HARQ 误包率折减。接收 MAC 在 burst 路径执行无反馈的首次成功交付。
- MT-SR 和 Both 下，每个顶层 `ue[i]` 表示一个物理终端，其 `radio[0]` 和 `radio[1]` 共用位置并分别静态附着到主、备用 gNB。每条路径使用自己的 Simu5G NR 协议栈、IP 地址和内部 MAC ID。两个副本使用同一个逻辑包序号，目的端共用选收和去重状态。
- 当前模式采用单载波、slot 粒度、静态附着和仿真启动时加载的固定调度表。`Both` 要求两条路径的每个方向安排 2–4 次传输，并校验各次 DL 在两条路径的 slot 一致。Normal、Dynamic、MT-SR 示例的原生 MAC HARQ 上限均为零次动态重传。
