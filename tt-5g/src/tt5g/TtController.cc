#include "tt5g/TtController.h"

#include <algorithm>
#include <climits>
#include <fstream>

#include "simu5g/common/binder/Binder.h"
#include "simu5g/stack/mac/LteMacBase.h"
#include "tt5g/TtRadio.h"

using namespace omnetpp;

namespace tt5g {

Define_Module(TtController);

TtController& TtController::find(const cModule *module)
{
    // 返回控制器对象的引用
    return *check_and_cast<TtController *>(module->getSimulation()->getSystemModule()->getSubmodule("ttController"));
}

void TtController::initialize(int stage)
{
    if (stage == inet::INITSTAGE_LAST) // 其他模块完成初始化后，这个阶段进行检查
        verifyTopology();
    if (stage != inet::INITSTAGE_LOCAL)
        return;

    auto network = getParentModule();
    auto aggregation = network->getSubmodule("carrierAggregation"); // 获取分量载波，每个分量载波都有自己的中心频率，时隙配置和可调度的频域资源
    if (aggregation->par("numComponentCarriers").intValue() != 1)
        throw cRuntimeError("TT-5G requires exactly one component carrier");
    auto component = aggregation->getSubmodule("componentCarrier", 0);
    if (component->par("useTdd").boolValue())
        throw cRuntimeError("TT-5G requires FDD"); // 开启FDD
    auto numerology = component->par("numerologyIndex").intValue(); // 这个参数决定相邻子载波之间隔多远，也决定一个时隙有多长（\mu 每增加1，子载波间隔翻倍，时隙减半）
    if (numerology < 0 || numerology > 4)
        throw cRuntimeError("Unsupported NR numerology");
    slotDuration_ = SimTime(1000000 >> numerology, SIMTIME_NS);
    carrier_ = inet::GHz(component->par("carrierFrequency").doubleValueInUnit("GHz"));
    numBands_ = component->par("numBands").intValue();
    enabled_ = par("enableTt");
    activationSlot_ = par("activationSlot").intValue();
    const std::string mode = par("mode").stringValue();
    if (mode == "DHarq")
        mode_ = Mode::DHarq;
    else if (mode == "MtSr")
        mode_ = Mode::MtSr;
    else if (mode == "Both")
        mode_ = Mode::Both;
    else if (mode != "Normal")
        throw cRuntimeError("Unknown TT mode %s", mode.c_str());

    numGnbs_ = network->getSubmodule("secondaryGnb") ? 2 : 1;
    const auto processingSlots = par("processingSlots").intValue();
    if (activationSlot_ < 0 || activationSlot_ > SIMTIME_MAX.raw() / slotDuration_.raw() ||
        processingSlots < 0 || processingSlots > INT_MAX)
        throw cRuntimeError("Invalid activationSlot or processingSlots");
    processingDelay_ = at(processingSlots); // 设置处理延迟
    try {
        std::ifstream requirements(par("flowFile").stringValue());
        std::ifstream timetable(par("scheduleFile").stringValue());
        flows_ = TtScheduleTable::readFlows(requirements);
        schedule_ = TtScheduleTable::read(timetable);
        if (par("useScheduledFlows").boolValue())
            schedule_.selectScheduledFlows(flows_);
        schedule_.validate(flows_, network->par("numUe").intValue(), numGnbs_,
                           numBands_, processingSlots, mode_);
        if (usesBurst())
            schedule_.prepareHarqSegments();
        schedule_.activate(activationSlot_);
    }
    catch (const std::exception& error) {
        throw cRuntimeError("TT configuration (%s, %s): %s", par("flowFile").stringValue(),
                            par("scheduleFile").stringValue(), error.what());
    }
}

void TtController::verifyTopology()
{
    auto binder = check_and_cast<simu5g::Binder *>(getParentModule()->getSubmodule("binder"));
    for (const auto& spec : flows_) {
        for (int replica = 0; replica < replicas(); ++replica) {
            for (auto direction : {Direction::UL, Direction::DL}) { // 判断数据包上行还是下行
                const auto& entry = leg(spec.flowId, direction, replica);
                const auto ue = ueMacId(entry);
                const auto gnb = gnbId(entry.gnbId);
                if (binder->getServingNode(ue) != gnb)
                    throw cRuntimeError("UE %d is not attached to gNB %d as scheduled for flow %d",
                                        entry.ueId, entry.gnbId, spec.flowId); 
                bearers_.emplace(std::make_tuple(spec.drbId, direction, ue), &spec); // 这个UE在这个方向使用的drb，对应当前这条流
                if (!enabled_)
                    continue;
                auto ueMac = check_and_cast<TtNrMacUe *>(binder->getMacByNodeId(ue));
                auto gnbMac = check_and_cast<TtNrMacGnb *>(binder->getMacByNodeId(gnb));
                if (ueMac->par("harqFbEvaluationTimer").intValue() != 1 ||
                    gnbMac->par("harqFbEvaluationTimer").intValue() != 1 || // harqFbEvaluationTimer表示控制器接收端何时可以处理HARQ反馈，设为1表示收到数据后无需额外等待时隙
                    ueMac->par("maxHarqRtx").intValue() != 0 || gnbMac->par("maxHarqRtx").intValue() != 0) // 普通HARQ允许的额外重传次数为0，收到NACK不安排重传
                    throw cRuntimeError("The TT table assumes harqFbEvaluationTimer=1 and maxHarqRtx=0");
            }
        }
    }
}

void TtController::handleMessage(cMessage *message)
{
    throw cRuntimeError("Unexpected TT controller message: %s", message->getName());
}

const TtFlowSpec& TtController::flow(int id) const
{
    for (const auto& spec : flows_)
        if (spec.flowId == id)
            return spec;
    throw cRuntimeError("Unknown TT flow %d", id);
}

const TtFlowSpec *TtController::flowForBearer(int drb, Direction direction, simu5g::MacNodeId ue) const
{
    const auto found = bearers_.find({drb, direction, ue});
    return found == bearers_.end() ? nullptr : found->second; // 返回（drb，方向，ue）对应的TT流配置
}

cModule *TtController::ueRadio(int logicalId, int replica) const
{
    auto ue = getParentModule()->getSubmodule("ue", logicalId);
    if (ue) {
        auto radio = replicas() == 1 ? ue : ue->getSubmodule("radio", replica);
        if (radio)
            return radio;
    }
    throw cRuntimeError("Missing radio for UE %d, replica %d", logicalId, replica);
}

simu5g::MacNodeId TtController::ueMacId(const TtScheduleEntry& entry) const
{
    auto mac = ueRadio(entry.ueId, entry.replicaId)->getModuleByPath(".cellularNic.nrMac");
    return check_and_cast<simu5g::LteMacBase *>(mac)->getMacNodeId();
}

simu5g::MacNodeId TtController::gnbId(int logicalId) const
{
    if (logicalId < 1 || logicalId > numGnbs_)
        throw cRuntimeError("Unknown gNB %d", logicalId);
    auto mac = getParentModule()->getModuleByPath(logicalId == 1 ? ".gnb.cellularNic.mac" : ".secondaryGnb.cellularNic.mac");
    return check_and_cast<simu5g::LteMacBase *>(mac)->getMacNodeId();
}

int TtController::logicalGnb(simu5g::MacNodeId id) const //传入的是gnb的mac节点id，查找这个基站在调度表里编号多少
{
    for (int logical = 1; logical <= numGnbs_; ++logical)
        if (gnbId(logical) == id)
            return logical;
    throw cRuntimeError("Serving gNB is outside the TT topology");
}

int TtController::replicaFor(int id, Direction direction, simu5g::MacNodeId ue, simu5g::MacNodeId gnb) const //查这条链路属于哪个副本
{
    for (int replica = 0; replica < replicas(); ++replica) {
        const auto& path = leg(id, direction, replica);
        if (ueMacId(path) == ue && gnbId(path.gnbId) == gnb)
            return replica;
    }
    return -1;
}

int64_t TtController::currentSlot() const
{
    return simTime().raw() / slotDuration_.raw();
}

std::vector<const TtScheduleEntry *> TtController::opportunities(int gnb, Direction direction, int64_t slot) const // 查找这个时隙上有哪些预定的TT发送机会
{
    return enabled_ ? schedule_.entriesAt(gnb, direction, slot) : std::vector<const TtScheduleEntry *>{};
}

void TtController::bindRlc(int id, Direction direction, int replica, TtNrRlcUmTxEntity *rlc)
{
    auto& transmitter = transmitters_[{id, direction, replica}];
    if (transmitter && static_cast<TtNrRlcUmTxEntity *>(transmitter) != rlc)
        throw cRuntimeError("Multiple RLC TX entities bound to TT flow %d on the same leg", id);
    transmitter = rlc;
}

TtNrRlcUmTxEntity *TtController::rlc(int id, Direction direction, int replica) const
{
    auto iter = transmitters_.find({id, direction, replica});
    return iter == transmitters_.end() ? nullptr : static_cast<TtNrRlcUmTxEntity *>(iter->second);
}

void TtController::record(int id, const std::string& name, double value)
{
    Enter_Method_Silent();
    auto& vector = metrics_[id].vectors[name];
    if (!vector) {
        auto fullName = "flow" + std::to_string(id) + "." + name;
        vector = std::make_unique<cOutVector>(fullName.c_str());
        vector->setInterpolationMode(cOutVector::NONE);
    }
    vector->record(value);
}

void TtController::generated(int id, int64_t sequence, simtime_t deadline)
{
    if (!metrics_[id].packets.emplace(sequence, Delivery{deadline}).second)  // .packets是这条流的包登记表，键为sequence，值为deadline
        throw cRuntimeError("Duplicate generated sequence for TT flow %d", id);
}

void TtController::delivered(int id, int64_t sequence, simtime_t generatedAt)
{
    auto& metrics = metrics_.at(id);
    auto& packet = metrics.packets.at(sequence); // 获取到这个序列号的包
    if (packet.arrived) {
        ++metrics.counters["duplicates"];
        return;
    }
    packet.arrived = true;
    packet.onTime = simTime() <= packet.deadline; //是否按时到达
    const auto latency = simTime() - generatedAt; // 端到端时延
    metrics.minLatency = std::min(metrics.minLatency, latency);
    metrics.maxLatency = std::max(metrics.maxLatency, latency);
    record(id, "e2eLatency", latency.dbl());
}

static std::string metric(const TtScheduleEntry& e, const std::string& name)
{
    return std::string(e.direction == Direction::UL ? "ul." : "dl.") + name;
}

void TtController::scheduled(const TtScheduleEntry& entry) // 用来统计TT调度表中的发送机会
{
    auto& counts = metrics_[entry.flowId].counters;
    ++counts[metric(entry, "scheduledOpportunities")];
    counts[metric(entry, "reservedRb")] += entry.rbCount;
    record(entry.flowId, metric(entry, "ttScheduledTime"), at(currentSlot()).dbl());
}

void TtController::sent(const TtScheduleEntry& entry, simtime_t scheduledAt) // 用来统计实际从MAC层发出的数量
{
    auto& counts = metrics_[entry.flowId].counters;
    ++counts[metric(entry, "transmissions")];
    ++counts[metric(entry, "replica" + std::to_string(entry.replicaId) + "Tx")];
    counts[metric(entry, "usedRb")] += entry.rbCount;
    record(entry.flowId, metric(entry, "actualMacTxTime"), simTime().dbl());
    record(entry.flowId, metric(entry, "schedulingDeviation"), (simTime() - scheduledAt).dbl());
}

void TtController::missed(const TtScheduleEntry& entry, bool capacity, bool harqBusy)
{
    ++metrics_[entry.flowId].counters[metric(entry, "missedOpportunity")];
    ++metrics_[entry.flowId].counters[metric(entry, capacity ? "insufficientTbs" : harqBusy ? "harqBusy" : "notReady")];
}

void TtController::decoded(int id, Direction direction, int replica, bool success)
{
    const std::string prefix = direction == Direction::UL ? "ul." : "dl.";
    auto& counts = metrics_[id].counters;
    ++counts[prefix + (success ? "phyDecoded" : "phyDecodeFailure")];
    ++counts[prefix + "replica" + std::to_string(replica) + (success ? "Decoded" : "DecodeFailure")];
}

void TtController::firstDecode(int id, Direction direction, int replica)
{
    const std::string prefix = direction == Direction::UL ? "ul." : "dl.";
    record(id, prefix + "replica" + std::to_string(replica) + ".firstDecodeTime", simTime().dbl());
}

void TtController::ordinaryAtReservation(Direction direction)
{
    ++(direction == Direction::UL ? ordinaryAtUlReservation_ : ordinaryAtDlReservation_);
}

void TtController::finish()
{
    recordScalar("scheduleConflict", 0);
    recordScalar("ordinaryAtUlReservation", ordinaryAtUlReservation_);
    recordScalar("ordinaryAtDlReservation", ordinaryAtDlReservation_);
    for (const auto& spec : flows_) {
        const auto& m = metrics_[spec.flowId];
        const std::string prefix = "flow" + std::to_string(spec.flowId) + ".";
        auto scalar = [&](const std::string& name, double value) {
            recordScalar((prefix + name).c_str(), value);
        };
        int64_t received = 0, onTime = 0, late = 0, denominator = 0, observedReceived = 0;
        for (const auto& [sequence, packet] : m.packets) {
            received += packet.arrived;
            late += packet.arrived && !packet.onTime;
            if (packet.deadline <= simTime()) {
                ++denominator;
                onTime += packet.onTime;
                observedReceived += packet.arrived;
            }
        }
        scalar("generated", m.packets.size());
        scalar("reliabilityTarget", spec.reliabilityTarget);
        scalar("received", received);
        scalar("late", late);
        scalar("deadlineObserved", denominator);
        scalar("deadlineMet", onTime);
        if (denominator) {
            scalar("deadlineSatisfaction", static_cast<double>(onTime) / denominator);
            scalar("reliability", static_cast<double>(observedReceived) / denominator);
        }
        if (received)
            scalar("e2eJitter", (m.maxLatency - m.minLatency).dbl());
        for (const auto& [name, count] : m.counters)
            scalar(name, count);
        for (const std::string leg : {"ul.", "dl."}) {
            const auto reserved = m.counters.find(leg + "reservedRb");
            const auto used = m.counters.find(leg + "usedRb");
            if (reserved != m.counters.end()) {
                const double usedBlocks = used == m.counters.end() ? 0.0 : static_cast<double>(used->second);
                scalar(leg + "reservationUtilization", usedBlocks / reserved->second);
                const auto elapsedSlots = currentSlot() - activationSlot_;
                if (elapsedSlots > 0)
                    scalar(leg + "rbUtilization", usedBlocks / (static_cast<double>(elapsedSlots) * numBands_ * replicas()));
            }
        }
    }
}

} // namespace tt5g
