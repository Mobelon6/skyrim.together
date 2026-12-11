#include <Structs/ActionReplayChain.h>
#include <Structs/WireRead.h>

using TiltedPhoques::Serialization;

bool ActionReplayChain::operator==(const ActionReplayChain& acRhs) const noexcept
{
    return ResetAnimationGraph == acRhs.ResetAnimationGraph && Actions == acRhs.Actions;
}

bool ActionReplayChain::operator!=(const ActionReplayChain& acRhs) const noexcept
{
    return !this->operator==(acRhs);
}

void ActionReplayChain::Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteBool(aWriter, ResetAnimationGraph);
    aWriter.WriteBits(Actions.size() & 0xFF, 8);
    for (size_t i = 0; i < Actions.size(); ++i)
    {
        Actions[i].GenerateDifferential(ActionEvent{}, aWriter);
    }
}

bool ActionReplayChain::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    uint8_t count{};
    if (!WireRead::Bits(aReader,ResetAnimationGraph,1)||
        !WireRead::Bits(aReader,count,8)) return false;
    Actions.clear();
    for (unsigned i=0;i<count;++i)
    {
        ActionEvent action{};
        if (!action.ApplyDifferential(aReader)) return false;
        Actions.push_back(std::move(action));
    }
    return true;
}
