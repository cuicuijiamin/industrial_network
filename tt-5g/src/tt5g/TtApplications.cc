#include "inet/common/InitStages.h"
#include "inet/common/packet/Packet.h"
#include "inet/networklayer/common/L3AddressResolver.h"
#include "inet/transportlayer/contract/udp/UdpSocket.h"
#include "tt5g/TtController.h"
#include "tt5g/TtPackets_m.h"

using namespace inet;
using namespace omnetpp;
// app层 发送端TtPeriodicUdpApp 接收端TtUdpSink
namespace tt5g {

class TtPeriodicUdpApp : public cSimpleModule {
  protected:
    int numInitStages() const override { return NUM_INIT_STAGES; }
    void initialize(int stage) override
    {
        if (stage != INITSTAGE_APPLICATION_LAYER)
            return;
        controller_ = &TtController::find(this);
        flow_ = &controller_->flow(par("flowId").intValue());
        replica_ = par("replica").intValue();
        if (replica_ < 0 || replica_ >= controller_->replicas())
            throw cRuntimeError("Invalid TT application replica %d", replica_);
        const auto sourceIndex = controller_->leg(flow_->flowId, Direction::UL, replica_).ueId;
        const auto destinationIndex = controller_->leg(flow_->flowId, Direction::DL, replica_).ueId;
        auto host = getParentModule();
        if (host != controller_->ueRadio(sourceIndex, replica_))
            throw cRuntimeError("TT source app must run on configured source UE for flow %d", flow_->flowId);
        const auto dest = controller_->ueRadio(destinationIndex, replica_);
        destination_ = L3AddressResolver().addressOf(dest, L3AddressResolver::ADDR_IPv4);
        port_ = par("destPort").intValue();
        socket_.setOutputGate(gate("socketOut"));
        socket_.bind(-1);
        socket_.setDscp(flow_->drbId);
        timer_ = new cMessage("generate TT packet");
        // TT 调度的启用时刻 + 流的offset
        scheduleAt(controller_->at(controller_->activationSlot()) + controller_->at(flow_->generationSlot), timer_);
    }

    void handleMessage(cMessage *message) override
    {
        if (message != timer_) {
            delete message;
            return;
        }
        // 处理定时发送message
        auto packet = new Packet("TtUdpData"); //包的名称是TtUdpData
        auto payload = makeShared<TtPayload>();
        payload->setChunkLength(B(flow_->packetBytes));
        payload->setFlowId(flow_->flowId);
        payload->setSequence(sequence_++);
        payload->setGeneratedAt(simTime());
        payload->setDeadline(simTime() + controller_->at(flow_->deadlineSlots));
        packet->insertAtBack(payload);
        if (replica_ == 0)
            // 接收端收到包后，控制器会判断是否按时送达
            controller_->generated(flow_->flowId, payload->getSequence(), payload->getDeadline()); //向控制器登记这个包，同一个逻辑包只登记一次

        socket_.sendTo(packet, destination_, port_);
        scheduleAt(simTime() + controller_->at(flow_->periodSlots), timer_);
    }

  public:
    ~TtPeriodicUdpApp() override { cancelAndDelete(timer_); }

  private:
    UdpSocket socket_;
    cMessage *timer_ = nullptr;
    TtController *controller_ = nullptr;
    const TtFlowSpec *flow_ = nullptr;
    L3Address destination_;
    int port_ = -1;
    int replica_ = 0;
    int64_t sequence_ = 0;
};

class TtUdpSink : public cSimpleModule, public UdpSocket::ICallback {
  protected:
    int numInitStages() const override { return NUM_INIT_STAGES; }
    void initialize(int stage) override
    {
        if (stage != INITSTAGE_APPLICATION_LAYER)
            return;
        socket_.setOutputGate(gate("socketOut"));
        socket_.setCallback(this);
        socket_.bind(par("localPort").intValue());
    }

    void handleMessage(cMessage *message) override { socket_.processMessage(message); }

    void socketDataArrived(UdpSocket *, Packet *packet) override
    {
        auto data = packet->peekAtFront<TtPayload>();
        auto& controller = TtController::find(this);
        const auto& spec = controller.flow(data->getFlowId());
        bool isDestination = false;
        for (int replica = 0; replica < controller.replicas(); ++replica) {
            const int ue = controller.leg(spec.flowId, Direction::DL, replica).ueId;
            if (getParentModule() == controller.ueRadio(ue, replica))
                isDestination = true;
        }
        if (!isDestination)
            throw cRuntimeError("TT data arrived at the wrong UE for flow %d", spec.flowId);
        // 发送端通过generated登记包的生成 接收端通过deliver报告数据包已经收到
        controller.delivered(spec.flowId, data->getSequence(), data->getGeneratedAt());
        delete packet;
    }

    void socketErrorArrived(UdpSocket *, Indication *indication) override { delete indication; }
    void socketClosed(UdpSocket *) override {}

  private:
    UdpSocket socket_;
};

Define_Module(TtPeriodicUdpApp);
Define_Module(TtUdpSink);

} // namespace tt5g
