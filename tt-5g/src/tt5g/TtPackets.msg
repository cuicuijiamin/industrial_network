import inet.common.packet.chunk.Chunk;
import inet.common.TagBase;

namespace tt5g;

class TtPayload extends inet::FieldsChunk
{
    int flowId;
    int64_t sequence;
    simtime_t generatedAt;
    simtime_t deadline;
}

class TtTransmissionTag extends inet::TagBase
{
    int flowId;
    int64_t slot;
    int replica;
    int segment;
}
