#pragma once

#include <map>
#include <memory>
#include <tuple>
#include <omnetpp.h>

#include "simu5g/common/LteCommon.h"
#include "tt5g/TtScheduleTable.h"

namespace tt5g {

class TtNrRlcUmTxEntity;

class TtController : public omnetpp::cSimpleModule {
  public:
    static TtController& find(const omnetpp::cModule *module);
    const TtFlowSpec& flow(int id) const;
    const TtFlowSpec *flowForBearer(int drb, Direction direction, simu5g::MacNodeId ue) const;
    omnetpp::cModule *ueRadio(int logicalId, int replica) const;
    simu5g::MacNodeId ueMacId(const TtScheduleEntry& entry) const;
    simu5g::MacNodeId gnbId(int logicalId) const;
    int logicalGnb(simu5g::MacNodeId id) const;
    int replicas() const { return replicaCount(mode_); }
    bool usesBurst() const { return usesHarqBurst(mode_); }
    int64_t remainingRbs(const TtScheduleEntry& entry) const { return schedule_.remainingRbs(entry); }
    const TtScheduleEntry& leg(int flow, Direction direction, int replica) const { return schedule_.leg(flow, direction, replica); }
    int replicaFor(int flow, Direction direction, simu5g::MacNodeId ue, simu5g::MacNodeId gnb) const;
    inet::GHz carrier() const { return carrier_; }
    omnetpp::simtime_t at(int64_t slot) const { return slotDuration_ * slot; }
    omnetpp::simtime_t slotDuration() const { return slotDuration_; }
    int64_t activationSlot() const { return activationSlot_; }
    int64_t currentSlot() const;
    omnetpp::simtime_t processingDelay() const { return processingDelay_; }
    bool enabled() const { return enabled_; }
    std::vector<const TtScheduleEntry *> opportunities(int gnb, Direction direction, int64_t slot) const;

    void bindRlc(int flowId, Direction direction, int replica, TtNrRlcUmTxEntity *rlc);
    TtNrRlcUmTxEntity *rlc(int flowId, Direction direction, int replica) const;
    void generated(int flowId, int64_t sequence, omnetpp::simtime_t deadline);
    void delivered(int flowId, int64_t sequence, omnetpp::simtime_t generatedAt);
    void scheduled(const TtScheduleEntry& entry);
    void sent(const TtScheduleEntry& entry, omnetpp::simtime_t scheduledAt);
    void missed(const TtScheduleEntry& entry, bool capacity, bool harqBusy = false);
    void decoded(int flowId, Direction direction, int replica, bool success);
    void firstDecode(int flowId, Direction direction, int replica);
    void ordinaryAtReservation(Direction direction);

  protected:
    int numInitStages() const override { return inet::NUM_INIT_STAGES; }
    void initialize(int stage) override;
    void handleMessage(omnetpp::cMessage *message) override;
    void finish() override;

  private:
    struct Delivery {
        omnetpp::simtime_t deadline;
        bool arrived = false;
        bool onTime = false;
    };
    struct FlowMetrics {
        std::map<int64_t, Delivery> packets;
        std::map<std::string, std::unique_ptr<omnetpp::cOutVector>> vectors;
        std::map<std::string, int64_t> counters;
        omnetpp::simtime_t minLatency = omnetpp::SimTime::getMaxTime();
        omnetpp::simtime_t maxLatency;
    };

    TtScheduleTable schedule_;
    std::vector<TtFlowSpec> flows_;
    std::map<std::tuple<int, Direction, int>, omnetpp::opp_component_ptr<TtNrRlcUmTxEntity>> transmitters_;
    std::map<int, FlowMetrics> metrics_;
    omnetpp::simtime_t slotDuration_;
    omnetpp::simtime_t processingDelay_;
    inet::GHz carrier_{0};
    int64_t activationSlot_ = 0;
    int numGnbs_ = 1;
    int numBands_ = 0;
    bool enabled_ = false;
    Mode mode_ = Mode::Normal;
    int64_t ordinaryAtUlReservation_ = 0;
    int64_t ordinaryAtDlReservation_ = 0;

    void record(int flowId, const std::string& name, double value);
    void verifyTopology();
    std::map<std::tuple<int, Direction, simu5g::MacNodeId>, const TtFlowSpec *> bearers_;
};

} // namespace tt5g
