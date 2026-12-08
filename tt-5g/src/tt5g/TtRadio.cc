#include "tt5g/TtRadio.h"

#include <algorithm>

#include "inet/networklayer/ipv4/Ipv4Header_m.h"
#include "simu5g/common/LteControlInfoTags_m.h"
#include "simu5g/common/QfiTag_m.h"
#include "simu5g/stack/mac/allocator/LteAllocationModule.h"
#include "simu5g/stack/mac/amc/LteAmc.h"
#include "simu5g/stack/mac/packet/LteMacPdu_m.h"
#include "tt5g/TtPackets_m.h"

using namespace omnetpp;
using namespace inet;

namespace tt5g {

Define_Module(TtNrRlcUmTxEntity);
Define_Module(TtNrMacUe);
Define_Module(TtNrMacGnb);
Define_Module(TtNrSchedulerGnbUl);
Define_Module(TtNrSchedulerGnbDl);
Define_Module(TtGnbForwarder);

static const TtFlowSpec *findFlow(const TtController& controller, const simu5g::FlowControlInfo& tag)
{
    if (tag.getDirection() == simu5g::UL)
        return controller.flowForBearer(simu5g::num(tag.getDrbId()), Direction::UL, tag.getSourceId());
    if (tag.getDirection() == simu5g::DL)
        return controller.flowForBearer(simu5g::num(tag.getDrbId()), Direction::DL, tag.getDestId());
    return nullptr;
}

bool TtNrRlcUmTxEntity::interceptSdu(Packet *packet)
{
    auto& controller = TtController::find(this);
    const auto tag = packet->getTag<simu5g::FlowControlInfo>();
    const auto *flow = findFlow(controller, *tag);
    if (!controller.enabled() || !flow)
        return false;

    const auto direction = tag->getDirection() == simu5g::UL ? Direction::UL : Direction::DL;
    const auto ue = direction == Direction::UL ? tag->getSourceId() : tag->getDestId();
    const auto gnb = direction == Direction::UL ? tag->getDestId() : tag->getSourceId();
    const int replica = controller.replicaFor(flow->flowId, direction, ue, gnb);
    if (replica < 0)
        throw cRuntimeError("TT flow %d arrived on an unexpected NR bearer", flow->flowId);

    controller.bindRlc(flow->flowId, direction, replica, this); // 登记RLC实体
    discardExpired(); // 清理缓冲区中过期的SDU，从上层交给RLC的数据包称为SDU
    if (sduBuffer->hasData())
        throw cRuntimeError("TT bearer for flow %d already has an unexpired SDU", flow->flowId);
    expires_ = packet->getCreationTime() + controller.at(flow->deadlineSlots);
    if (expires_ <= simTime())
        delete packet;
    else
        storeSdu(packet);
    // No dynamic MAC backlog notification or BSR for an admitted TT bearer.
    return true;
}

void TtNrRlcUmTxEntity::discardExpired()
{
    if (simTime() >= expires_ && sduBuffer->hasData())
        clearQueue();
}

int TtNrRlcUmTxEntity::pduBudget(unsigned int capacity, int currentRbs, int64_t remainingRbs) // 用来计算当前TT发送机会应该让RLC构造一个多大的PDU,返回SDU数据字节数+RLC头字节数
{
    Enter_Method_Silent();
    discardExpired();
    uint32_t remaining = 0, offset = 0;
    if (!sduBuffer->peekHead(remaining, offset))
        return 0;
    const auto completeHeader = simu5g::nrUmHeaderBytes(simu5g::NRUM_COMPLETE, snFieldLength());
    if (remainingRbs == currentRbs) {
        const auto header = offset ? simu5g::nrUmHeaderBytes(simu5g::NRUM_CONTINUATION, snFieldLength()) : completeHeader;
        const uint64_t required = static_cast<uint64_t>(remaining) + header;
        return required <= capacity ? static_cast<int>(required) : -1;
    }

    const auto header = simu5g::nrUmHeaderBytes(offset ? simu5g::NRUM_CONTINUATION : simu5g::NRUM_FIRST, snFieldLength());
    // Leave a segment for subsequent reservations even when the current TBS could carry the whole SDU.
    const uint64_t share = std::max<uint64_t>(1, static_cast<uint64_t>(remaining) * currentRbs / remainingRbs);
    const uint64_t limit = offset ? static_cast<uint64_t>(remaining) + header - 1 :
                                    static_cast<uint64_t>(remaining) + completeHeader - 1;
    const auto budget = std::min<uint64_t>({capacity, share + header, limit});
    return budget > header ? static_cast<int>(budget) : -1;
}

// MAC会向RLC发出请求，先用pduBudget算出预算，再调用request
void TtNrRlcUmTxEntity::request(int bytes)
{
    Enter_Method_Silent();
    rlcPduMake(bytes);
}

template<class Base, Direction Leg>
int TtMac<Base, Leg>::logicalGnb(TtController& controller)
{
    const auto id = Leg == Direction::UL ? this->binder_->getServingNode(this->getMacNodeId()) : this->getMacNodeId();
    return controller.logicalGnb(id);
}

template<class Base, Direction Leg>
void TtMac<Base, Leg>::handleSelfMessage()
{
    Base::handleSelfMessage();
    auto& controller = TtController::find(this);
    const auto slot = controller.currentSlot();
    if (!pending_.empty())
        throw cRuntimeError("A TT RLC request did not complete within its slot");
    for (auto entry : controller.opportunities(logicalGnb(controller), Leg, slot))
        if (Leg == Direction::DL || controller.ueMacId(*entry) == this->getMacNodeId())
            execute(controller, *entry);
}

template<class Base, Direction Leg>
void TtMac<Base, Leg>::execute(TtController& controller, const TtScheduleEntry& entry)
{
    controller.scheduled(entry);
    if (entry.attemptId > 0) {
        const auto found = transportBlocks_.find({entry.flowId, entry.segmentId});
        const auto cycleStart = controller.currentSlot() - entry.offsetSlot;
        if (found == transportBlocks_.end() || found->second.cycleStart != cycleStart)
            controller.missed(entry, false);
        else
            transmitBurstAttempt(entry);
        return;
    }
    auto transmitter = controller.rlc(entry.flowId, Leg, entry.replicaId);
    if (!transmitter) {
        controller.missed(entry, false);
        return;
    }

    auto gnb = check_and_cast<simu5g::NrMacGnb *>(this->binder_->getMacByNodeId(controller.gnbId(entry.gnbId)));
    auto amc = gnb->getAmc();
    const auto carrier = controller.carrier();
    const auto ue = controller.ueMacId(entry);
    constexpr auto direction = Leg == Direction::UL ? simu5g::UL : simu5g::DL;
    auto tx = amc->computeTxParams(ue, direction, carrier);
    unsigned int capacity = 0;
    for (int rb = entry.rbStart; rb < entry.rbStart + entry.rbCount; ++rb)
        capacity += amc->computeBytesOnNRbs(ue, static_cast<simu5g::Band>(rb), 0, 1, direction, carrier);
    const auto pduCapacity = capacity > simu5g::MAC_HEADER ? capacity - simu5g::MAC_HEADER : 0;
    const int budget = transmitter->pduBudget(pduCapacity, entry.rbCount, controller.remainingRbs(entry));
    if (budget <= 0) {
        controller.missed(entry, budget < 0);
        return;
    }

    pending_[entry.flowId].push_back(Pending{&entry, tx, controller.currentSlot()});
    transmitter->request(budget);
}

static void setAllocation(simu5g::UserControlInfo& tx, const TtScheduleEntry& entry)
{
    simu5g::RbMap bands;
    for (int rb = entry.rbStart; rb < entry.rbStart + entry.rbCount; ++rb)
        bands[simu5g::MACRO][static_cast<simu5g::Band>(rb)] = 1;
    tx.setGrantedBlocks(bands);
    tx.setTotalGrantedBlocks(entry.rbCount);
}

template<class Base, Direction Leg>
void TtMac<Base, Leg>::handleUpperMessage(cPacket *message)
{
    auto packet = check_and_cast<Packet *>(message);
    auto& controller = TtController::find(this);
    auto info = packet->findTag<simu5g::FlowControlInfo>();
    const auto *flow = info ? findFlow(controller, *info) : nullptr;
    if (!controller.enabled() || !flow) {
        Base::handleUpperMessage(message);
        return;
    }

    auto found = pending_.find(flow->flowId);
    if (found == pending_.end())
        throw cRuntimeError("Unsolicited RLC PDU for TT flow %d", flow->flowId);
    const auto request = std::move(found->second.front());
    found->second.pop_front();
    if (found->second.empty())
        pending_.erase(found);
    const auto& entry = *request.entry;
    const auto dest = info->getDestId();
    const auto carrier = controller.carrier();
    auto pdu = new Packet("TtMacPdu");
    auto header = makeShared<simu5g::LteMacPdu>();
    header->setHeaderLength(simu5g::MAC_HEADER);
    header->setMacPduId(header->getId());
    this->drop(packet);
    header->pushSdu(packet, this->drbIdToLcid(info->getDrbId()));
    pdu->insertAtFront(header);

    auto tx = pdu->addTag<simu5g::UserControlInfo>();
    tx->setSourceId(this->getMacNodeId());
    tx->setDestId(dest);
    tx->setDirection(info->getDirection());
    tx->setFrameType(simu5g::DATAPKT);
    tx->setCarrierFrequency(carrier);
    tx->setCw(0);
    tx->setTxMode(request.parameters.readTxMode());
    tx->setUserTxParams(request.parameters.dup());
    setAllocation(*tx, entry);
    auto tag = pdu->addTag<TtTransmissionTag>();
    tag->setFlowId(entry.flowId);
    tag->setSlot(request.slot);
    tag->setReplica(entry.replicaId);
    tag->setSegment(entry.segmentId);

    if (controller.usesBurst()) {
        transportBlocks_.insert_or_assign({entry.flowId, entry.segmentId},
            CachedTransportBlock{request.slot - entry.offsetSlot, std::unique_ptr<Packet>(pdu)});
        transmitBurstAttempt(entry);
        return;
    }
    auto& buffer = this->harqTxBuffers_[carrier][dest];
    if (!buffer)
        buffer = new simu5g::LteHarqBufferTx(this->binder_, this->harqProcesses(), this,
                check_and_cast<simu5g::LteMacBase *>(this->binder_->getMacByNodeId(dest)));
    // Release any already selected ordinary PDU before choosing an empty HARQ process.
    buffer->sendSelectedDown();
    const auto unit = buffer->firstAvailable();
    if (unit.first == HARQ_NONE || std::find(unit.second.begin(), unit.second.end(), 0) == unit.second.end()) {
        controller.missed(entry, false, true);
        delete pdu;
        return;
    }
    buffer->insertPdu(unit.first, 0, pdu);
    buffer->sendSelectedDown();
}

template<class Base, Direction Leg>
void TtMac<Base, Leg>::transmitBurstAttempt(const TtScheduleEntry& entry)
{
    auto pdu = transportBlocks_.at({entry.flowId, entry.segmentId}).packet->dup();
    auto tx = pdu->template getTagForUpdate<simu5g::UserControlInfo>();
    tx->setNdi(entry.attemptId == 0);
    tx->setTxNumber(entry.attemptId + 1);
    setAllocation(*tx, entry);
    pdu->template getTagForUpdate<TtTransmissionTag>()->setSlot(TtController::find(this).currentSlot());
    this->sendLowerPackets(pdu);
}

template<class Base, Direction Leg>
void TtMac<Base, Leg>::updateUserTxParam(cPacket *message)
{
    auto packet = check_and_cast<Packet *>(message);
    auto tag = packet->findTag<TtTransmissionTag>();
    auto& controller = TtController::find(this);
    if (!tag) {
        Base::updateUserTxParam(message);
        const auto tx = packet->findTag<simu5g::UserControlInfo>();
        if (!tx || tx->getFrameType() != simu5g::DATAPKT)
            return;
        const auto tt = controller.opportunities(logicalGnb(controller), Leg, controller.currentSlot());
        if (!tt.empty())
            controller.ordinaryAtReservation(Leg);
        for (auto entry : tt) {
            for (const auto& [antenna, bands] : tx->getGrantedBlocks())
                for (const auto& [rb, count] : bands)
                    if (count && rb >= entry->rbStart && rb < entry->rbStart + entry->rbCount)
                        throw cRuntimeError("Dynamic data uses TT RB %d in slot %lld", static_cast<int>(rb),
                                            static_cast<long long>(controller.currentSlot()));
        }
        return;
    }
    for (auto entry : controller.opportunities(logicalGnb(controller), Leg, tag->getSlot())) {
        if (entry->flowId == tag->getFlowId() && entry->segmentId == tag->getSegment()) {
            controller.sent(*entry, controller.at(tag->getSlot()));
            return;
        }
    }
    throw cRuntimeError("TT PDU has no corresponding resource reservation");
}

template<class Base, Direction Leg>
void TtMac<Base, Leg>::fromPhy(cPacket *message)
{
    auto packet = check_and_cast<Packet *>(message);
    auto tag = packet->findTag<TtTransmissionTag>();
    auto indication = packet->findTag<simu5g::PhyReceptionInd>();
    if (tag && indication) {
        auto& controller = TtController::find(this);
        const bool success = indication->getDeciderResult();
        constexpr auto receiveLeg = Leg == Direction::UL ? Direction::DL : Direction::UL;
        controller.decoded(tag->getFlowId(), receiveLeg, tag->getReplica(), success);
        if (controller.usesBurst()) {
            const auto block = packet->peekAtFront<simu5g::LteMacPdu>()->getMacPduId();
            const auto key = std::make_pair(tag->getFlowId(), tag->getSegment());
            auto delivered = deliveredBlocks_.find(key);
            if (success && (delivered == deliveredBlocks_.end() || delivered->second != block)) {
                deliveredBlocks_[key] = block;
                controller.firstDecode(tag->getFlowId(), receiveLeg, tag->getReplica());
                this->macPduUnmake(packet);
            }
            else
                delete packet;
            return;
        }
        if (success)
            controller.firstDecode(tag->getFlowId(), receiveLeg, tag->getReplica());
    }
    Base::fromPhy(message);
}

TtGnbForwarder::~TtGnbForwarder()
{
    for (auto packet : processing_)
        cancelAndDelete(packet);
}

static void reserve(TtController& controller, simu5g::LteAllocationModule& allocator,
                    simu5g::MacNodeId node, Direction direction, int64_t slot)
{
    for (auto entry : controller.opportunities(controller.logicalGnb(node), direction, slot)) {
        for (int rb = entry->rbStart; rb < entry->rbStart + entry->rbCount; ++rb) {
            // Reserve under the cell ID to keep these RBs out of per-UE dynamic grant maps.
            if (!allocator.addBlocks(simu5g::MACRO, static_cast<simu5g::Band>(rb), node, 1, 1))
                throw cRuntimeError("Unable to reserve RB %d for TT flow %d", rb, entry->flowId);
        }
    }
}

void TtNrSchedulerGnbUl::resetAllocator()
{
    simu5g::NrSchedulerGnbUl::resetAllocator();
    auto& controller = TtController::find(this);
    // The grant spends one slot on air and arrives after that slot's MAC tick.
    reserve(controller, *allocator_, mac_->getMacNodeId(), Direction::UL, controller.currentSlot() + 2);
}

void TtNrSchedulerGnbDl::resetAllocator()
{
    simu5g::LteSchedulerEnbDl::resetAllocator();
    auto& controller = TtController::find(this);
    reserve(controller, *allocator_, mac_->getMacNodeId(), Direction::DL, controller.currentSlot());
}

void TtGnbForwarder::toIpBs(Packet *packet)
{
    auto& controller = TtController::find(this);
    auto ipv4 = packet->peekAtFront<Ipv4Header>();
    const auto source = binder_->getNrMacNodeId(ipv4->getSrcAddress());
    const auto destination = binder_->getNrMacNodeId(ipv4->getDestAddress());
    const auto *flow = controller.flowForBearer(ipv4->getDscp(), Direction::UL, source);
    const int replica = flow ? controller.replicaFor(flow->flowId, Direction::UL, source, nodeId_) : -1;
    if (replica < 0 || controller.replicaFor(flow->flowId, Direction::DL, destination, nodeId_) != replica) {
        simu5g::Ip2Nic::toIpBs(packet);
        return;
    }
    processing_.insert(packet);
    scheduleAt(simTime() + controller.processingDelay(), packet);
}

void TtGnbForwarder::handleMessage(cMessage *message)
{
    if (message->isSelfMessage()) {
        auto packet = check_and_cast<Packet *>(message);
        processing_.erase(packet);
        toStackBs(packet);
    }
    else
        simu5g::Ip2Nic::handleMessage(message);
}

void TtGnbForwarder::attachFlowControlInfo(Packet *packet, Ipv4Address src, Ipv4Address dest, uint16_t tos)
{
    simu5g::Ip2Nic::attachFlowControlInfo(packet, src, dest, tos);
    auto& controller = TtController::find(this);
    const auto source = binder_->getNrMacNodeId(src);
    const auto destination = binder_->getNrMacNodeId(dest);
    const auto *flow = controller.flowForBearer(tos >> 2, Direction::UL, source);
    if (flow && controller.flowForBearer(tos >> 2, Direction::DL, destination) == flow)
        packet->addTagIfAbsent<simu5g::QfiReq>()->setQfi(simu5g::Qfi(tos >> 2));
}

} // namespace tt5g
