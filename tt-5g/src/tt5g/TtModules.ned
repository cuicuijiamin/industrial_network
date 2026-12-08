package tt_5g.tt5g;

import inet.applications.contract.IApp;
import simu5g.stack.ip2nic.Ip2Nic;
import simu5g.stack.mac.NrMacGnb;
import simu5g.stack.mac.NrMacUe;
import simu5g.stack.mac.scheduler.LteSchedulerEnbDl;
import simu5g.stack.mac.scheduler.NrSchedulerGnbUl;
import simu5g.stack.phy.channelmodel.Tr38901ChannelModel;
import simu5g.stack.rlc.NrRlcUmEntity;
import simu5g.stack.rlc.um.NrRlcUmTxEntity;

// 3GPP TR 38.901 InF-DL large-scale propagation with Simu5G fading and BLER.
simple InFactoryChannelModel extends Tr38901ChannelModel
{
    parameters:
        @class(tt5g::InFactoryChannelModel);
        double factoryClutterDensity = default(0.6);
        double factoryClutterSize @unit(m) = default(2m);
        dynamicLos = default(true);
        nodebHeight = default(3m);
}

simple TtController
{
    parameters:
        @class(tt5g::TtController);
        @display("i=block/cogwheel");
        bool enableTt = default(true);
        bool useScheduledFlows = default(false);
        string mode @enum(Normal,DHarq,MtSr,Both) = default("Normal");
        int activationSlot;
        int processingSlots;
        string flowFile;
        string scheduleFile;
}

simple TtPeriodicUdpApp like IApp
{
    parameters:
        @class(tt5g::TtPeriodicUdpApp);
        int flowId;
        int replica = default(0);
        int destPort;
    gates:
        input socketIn;
        output socketOut;
}

simple TtUdpSink like IApp
{
    parameters:
        @class(tt5g::TtUdpSink);
        int localPort;
    gates:
        input socketIn;
        output socketOut;
}

module TtNrMacGnb extends NrMacGnb
{
    parameters:
        @class(tt5g::TtNrMacGnb);
        ulSchedulerType = default("TtNrSchedulerGnbUl");
        dlSchedulerType = default("TtNrSchedulerGnbDl");
}

module TtNrMacUe extends NrMacUe
{
    parameters:
        @class(tt5g::TtNrMacUe);
}

simple TtNrSchedulerGnbUl extends NrSchedulerGnbUl
{
    parameters:
        @class(tt5g::TtNrSchedulerGnbUl);
}

simple TtNrSchedulerGnbDl extends LteSchedulerEnbDl
{
    parameters:
        @class(tt5g::TtNrSchedulerGnbDl);
}

simple TtNrRlcUmTxEntity extends NrRlcUmTxEntity
{
    parameters:
        @class(tt5g::TtNrRlcUmTxEntity);
}

module TtNrRlcUmEntity extends NrRlcUmEntity
{
    parameters:
        tx.typename = default("tt_5g.tt5g.TtNrRlcUmTxEntity");
}

simple TtGnbForwarder extends Ip2Nic
{
    parameters:
        @class(tt5g::TtGnbForwarder);
}
