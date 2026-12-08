#pragma once

#include <deque>
#include <map>
#include <set>

#include "simu5g/stack/ip2nic/Ip2Nic.h"
#include "simu5g/stack/mac/NrMacGnb.h"
#include "simu5g/stack/mac/NrMacUe.h"
#include "simu5g/stack/mac/scheduler/LteSchedulerEnbDl.h"
#include "simu5g/stack/mac/scheduler/NrSchedulerGnbUl.h"
#include "simu5g/stack/rlc/um/NrRlcUmTxEntity.h"
#include "tt5g/TtController.h"

namespace tt5g {

class TtNrRlcUmTxEntity : public simu5g::NrRlcUmTxEntity {
  public:
    int pduBudget(unsigned int capacity, int currentRbs, int64_t remainingRbs);
    void request(int bytes);

  protected:
    bool interceptSdu(inet::Packet *packet) override;

  private:
    omnetpp::simtime_t expires_;
    void discardExpired();
};

template<class Base, Direction Leg>
class TtMac : public Base {
  protected:
    void handleSelfMessage() override;
    void handleUpperMessage(omnetpp::cPacket *packet) override;
    void fromPhy(omnetpp::cPacket *packet) override;
    void updateUserTxParam(omnetpp::cPacket *packet) override;

  private:
    struct Pending {
        const TtScheduleEntry *entry;
        simu5g::UserTxParams parameters;
        int64_t slot;
    };
    struct CachedTransportBlock {
        int64_t cycleStart;
        std::unique_ptr<inet::Packet> packet;
    };
    using SegmentKey = std::pair<int, int>;
    std::map<int, std::deque<Pending>> pending_;
    std::map<SegmentKey, CachedTransportBlock> transportBlocks_;
    std::map<SegmentKey, long> deliveredBlocks_;

    void execute(TtController& controller, const TtScheduleEntry& entry);
    void transmitBurstAttempt(const TtScheduleEntry& entry);
    int logicalGnb(TtController& controller);
};

class TtNrMacUe : public TtMac<simu5g::NrMacUe, Direction::UL> {};
class TtNrMacGnb : public TtMac<simu5g::NrMacGnb, Direction::DL> {};

class TtNrSchedulerGnbUl : public simu5g::NrSchedulerGnbUl {
  protected:
    void resetAllocator() override;
};

class TtNrSchedulerGnbDl : public simu5g::LteSchedulerEnbDl {
  protected:
    void resetAllocator() override;
};

class TtGnbForwarder : public simu5g::Ip2Nic {
  public:
    ~TtGnbForwarder() override;

  protected:
    void toIpBs(inet::Packet *packet) override;
    void handleMessage(omnetpp::cMessage *message) override;
    void attachFlowControlInfo(inet::Packet *packet, inet::Ipv4Address src,
                               inet::Ipv4Address dest, uint16_t tos) override;

  private:
    std::set<inet::Packet *> processing_;
};

} // namespace tt5g
