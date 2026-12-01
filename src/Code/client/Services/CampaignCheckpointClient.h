#pragma once
#include <CampaignCheckpoint.h>
struct World;
namespace CampaignCheckpointClient
{
std::optional<CampaignCheckpoint::Record> Capture(World&) noexcept;
// True only if locally durable or already confirmed by the replica.
// A valid record may still be pending in memory when the local write fails.
bool Queue(CampaignCheckpoint::Record) noexcept;
// Native load target may execute on a worker. Exchange metadata only.
void ForgetLoaded() noexcept;
void NoteLoadedFile(std::string) noexcept;
void CompleteLoad() noexcept;
// Exact loaded ESS and authenticated replicated record; no teleport/replay.
std::optional<CampaignCheckpoint::Record> Loaded(World&) noexcept;
}
