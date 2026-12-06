#include "CampaignReplication.h"

namespace CampaignReplication
{
using CampaignJournal::Result;
Reply Serve(const CampaignJournal::Journal& journal, uint64_t campaign, std::string_view profile, const Pull& request)
{
    Reply reply;
    reply.Campaign=request.Campaign; reply.Nonce=request.Nonce; reply.Base=request.Base;
    if (!request.Nonce || !request.Campaign || request.Campaign!=campaign || request.Profile!=profile || !journal.Ready())
        return reply;
    const auto head=journal.DurableCurrent();
    if(request.Base.Revision>head.Revision) {reply.State=Status::Conflict;return reply;}
    const auto known=journal.At(request.Base.Revision);
    if (!known || *known!=request.Base)
    {
        reply.State=Status::Conflict; // no history or records disclosed on conflict
        return reply;
    }
    reply.Total=head.Revision;
    if (request.Base==head)
    {
        reply.State=Status::Current; reply.Target=head; return reply;
    }
    const auto next=request.Base.Revision+1;
    auto row=journal.Export(next);
    auto target=journal.At(next);
    if (!row || !target) return reply;
    reply.State=Status::Record;
    reply.Target=*target;
    reply.Row=std::move(*row);
    return reply;
}
Result Receive(CampaignJournal::Journal& journal, const Pull& request, const Reply& reply)
{
    if (!journal.Ready() || !request.Nonce || request.Campaign!=reply.Campaign ||
        request.Nonce!=reply.Nonce || request.Base!=reply.Base || request.Base!=journal.Current())
        return Result::Conflict;
    if (reply.State==Status::Current)
        return reply.Row.empty() && reply.Target==request.Base && reply.Total==request.Base.Revision ? Result::Duplicate : Result::Invalid;
    if (reply.State==Status::Conflict) return Result::Conflict;
    if (reply.State==Status::Unavailable || reply.State==Status::LiveOnly) return Result::StorageError;
    if (reply.State!=Status::Record || request.Base.Revision>=UINT32_MAX-1 ||
        reply.Target.Revision!=request.Base.Revision+1 || reply.Total<reply.Target.Revision)
        return Result::Invalid;
    return journal.ImportExpected(request.Base,reply.Target,reply.Row);
}
bool Link::OpenLiveOnly(uint64_t campaign)
{
    if (!campaign||m_automatic||Journal.Ready()) return false;
    Campaign=campaign;
    Profile=AutomaticProfile;
    m_automatic=true;
    m_mode=Mode::Failed;
    return true;
}
bool Link::OpenAutomatic(const std::filesystem::path& root,bool authority,uint64_t campaign,bool create)
{
    if (!root.is_absolute()||!campaign) return false;
    try
    {
        CampaignJournal::Journal journal;
        const auto directory=root/std::to_string(campaign);
        if (!journal.Open(directory/(authority?"authority":"replica"),campaign,AutomaticProfile,create)) return false;
        Root=directory; Campaign=campaign; Profile=AutomaticProfile;
        Journal=std::move(journal);
        m_automatic=true; m_mode=Mode::Ready;
        return true;
    }
    catch (...) { return false; }
}
}
