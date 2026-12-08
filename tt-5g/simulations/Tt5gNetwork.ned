package tt_5g.simulations;

import simu5g.simulations.nr.networks.SingleCell_Standalone;
import simu5g.common.binder.Binder;
import simu5g.common.carrierAggregation.CarrierAggregation;
import simu5g.corenetwork.bearerConfigurator.BearerConfigurator;
import simu5g.nodes.BackgroundCell;
import simu5g.nodes.NrUe;
import simu5g.nodes.Upf;
import simu5g.nodes.gNodeB;
import simu5g.world.radio.LteChannelControl;
import inet.networklayer.configurator.ipv4.Ipv4NetworkConfigurator;
import inet.networklayer.ipv4.RoutingTableRecorder;
import inet.node.ethernet.Eth10G;
import inet.node.inet.Router;
import inet.node.inet.StandardHost;
import tt_5g.tt5g.TtController;

network Tt5gNetwork extends SingleCell_Standalone
{
    parameters:
        numUe = default(2);
    submodules:
        ttController: TtController {
            @display("p=50,325");
        }
}

// One stationary device with a Simu5G NR stack for each gNB attachment.
module TtDualRadioUe
{
    parameters:
        double initialX @unit(m);
        double initialY @unit(m);
        double initialZ @unit(m) = default(1.5m);
        @display("i=device/cellphone");
    submodules:
        radio[2]: NrUe {
            nrServingNodeId = default(index + 1);
            mobility.initialX = parent.initialX;
            mobility.initialY = parent.initialY;
            mobility.initialZ = parent.initialZ;
        }
}

network Tt5gDualCell
{
    parameters:
        int numUe = default(2);
        int numBgCells = default(0);
        **.cellularNic.hasSdap = default(true);
        @display("i=block/network2;bgb=1000,1000");
    submodules:
        channelControl: LteChannelControl {
            @display("p=50,25");
        }
        routingRecorder: RoutingTableRecorder {
            @display("p=50,75");
        }
        configurator: Ipv4NetworkConfigurator {
            @display("p=50,125");
        }
        binder: Binder {
            @display("p=50,175");
        }
        bearerConfigurator: BearerConfigurator {
            @display("p=50,225");
        }
        carrierAggregation: CarrierAggregation {
            @display("p=50,275");
        }
        ttController: TtController {
            @display("p=50,325");
        }
        server: StandardHost {
            @display("p=212,118");
        }
        router: Router {
            @display("p=363,118");
        }
        upf: Upf {
            @display("p=527,118");
        }
        iUpf: Upf {
            @display("p=725,118");
        }
        gnb: gNodeB {
            @display("p=726,277");
        }
        secondaryGnb: gNodeB {
            @display("p=860,270");
        }
        bgCell[numBgCells]: BackgroundCell;
        ue[numUe]: TtDualRadioUe;
    connections:
        server.pppg++ <--> Eth10G <--> router.pppg++;
        router.pppg++ <--> Eth10G <--> upf.dnPppg;
        upf.pppg++ <--> Eth10G <--> iUpf.pppg++;
        iUpf.pppg++ <--> Eth10G <--> gnb.ppp;
        iUpf.pppg++ <--> Eth10G <--> secondaryGnb.ppp;
}
