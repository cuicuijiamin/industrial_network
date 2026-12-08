#include <algorithm>
#include <cmath>

#include "simu5g/stack/phy/channelmodel/StochasticChannelModel.h"
#include "simu5g/stack/phy/channelmodel/Tr38901PathLossModel.h"

namespace tt5g {
namespace {

// TR 38.901 V18.0.0, Tables 7.4.1-1 and 7.4.2-1, InF-DL.
class InFactoryPathLossModel : public simu5g::Tr38901PathLossModel
{
  public:
    InFactoryPathLossModel(double clutterDensity, double clutterSize)
    {
        if (!(clutterDensity >= 0.4 && clutterDensity < 1) ||
            !std::isfinite(clutterSize) || clutterSize <= 0)
            throw omnetpp::cRuntimeError("InF-DL requires clutter density in [0.4, 1) and positive clutter size");
        losDecayDistance_ = -clutterSize / std::log1p(-clutterDensity);
    }

    double computePathLoss(double d3D, double, bool los) override
    {
        if ((d3D < 1 || d3D > 600) && !tolerateMaxDistViolation_)
            throw omnetpp::cRuntimeError("InF-DL path loss requires 3D distances from 1 to 600 m (got %g m)", d3D);
        const auto logDistance = std::log10(std::clamp(d3D, 1.0, 600.0));
        const auto logFrequency = log10CarrierFrequencyGHz_;
        const auto losLoss = 31.84 + 21.5 * logDistance + 19 * logFrequency;
        if (los)
            return losLoss;

        const auto sparseClutterLoss = 33 + 25.5 * logDistance + 20 * logFrequency;
        const auto denseClutterLoss = 18.6 + 35.7 * logDistance + 20 * logFrequency;
        return std::max({losLoss, sparseClutterLoss, denseClutterLoss});
    }

    double computeLosProbability(double, double d2D) override
    {
        return std::exp(-d2D / losDecayDistance_);
    }

    double getShadowingStdDev(double, double, bool los) override
    {
        return los ? 4.0 : 7.2;
    }

  private:
    double losDecayDistance_;
};

} // namespace

class InFactoryChannelModel : public simu5g::StochasticChannelModel
{
  protected:
    simu5g::PathLossModel *createPathLossModel() override
    {
        return new InFactoryPathLossModel(par("factoryClutterDensity").doubleValue(),
                                          par("factoryClutterSize").doubleValueInUnit("m"));
    }
};

Define_Module(InFactoryChannelModel);

} // namespace tt5g
