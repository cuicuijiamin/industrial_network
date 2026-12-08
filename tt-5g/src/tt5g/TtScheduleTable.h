#pragma once

#include <cstdint>
#include <istream>
#include <vector>

namespace tt5g {

enum class Direction { UL, DL };
enum class Mode { Normal, DHarq, MtSr, Both };

constexpr int replicaCount(Mode mode)
{
    return mode == Mode::MtSr || mode == Mode::Both ? 2 : 1;
}

constexpr bool usesHarqBurst(Mode mode)
{
    return mode == Mode::DHarq || mode == Mode::Both;
}

struct TtFlowSpec {
    int flowId;
    int sourceUeId;
    int destinationUeId;
    int drbId;
    int packetBytes;
    int periodSlots;
    int generationSlot;
    int deadlineSlots;
    double reliabilityTarget = 0.999;
};

struct TtScheduleEntry {
    int flowId;
    int ueId;
    int gnbId;
    Direction direction;
    int periodSlots;
    int offsetSlot;
    int durationSlots;
    int carrierId;
    int rbStart;
    int rbCount;
    int attemptId;
    int replicaId;
    int segmentId = 0;
};

class TtScheduleTable {
  public:
    static TtScheduleTable read(std::istream& csv);
    static std::vector<TtFlowSpec> readFlows(std::istream& csv);
    void activate(int64_t slot);
    bool hasResourceConflict() const;
    std::vector<const TtScheduleEntry *> entriesAt(int gnbId, Direction direction, int64_t slot) const;
    bool isReserved(int gnbId, Direction direction, int carrierId, int64_t slot, int rb) const;
    const TtScheduleEntry& leg(int flowId, Direction direction, int replica) const;
    int64_t remainingRbs(const TtScheduleEntry& entry) const;
    void selectScheduledFlows(std::vector<TtFlowSpec>& flows) const;
    void prepareHarqSegments();
    void validate(const std::vector<TtFlowSpec>& flows, int numUes, int numGnbs,
                  int numBands, int processingSlots, Mode mode) const;

  private:
    std::vector<TtScheduleEntry> entries_;
    int64_t activationSlot_ = 0;
};

} // namespace tt5g
