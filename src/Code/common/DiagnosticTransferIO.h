#pragma once
#include <DiagnosticArchive.h>
#include <memory>

namespace RuntimeDiagnostics
{
// Workers never access World, transport or a game object. Dropping the
// handle cancels use of the result, not a blocking filesystem operation.
struct TransferReadJob
{
    std::atomic<int> State{0}; // 0 working, 1 ready, 2 refused
    ArchiveReport Report;
    CaptureLink Link;
    static std::shared_ptr<TransferReadJob> Start(fs::path root,std::string role,uint64_t capture)
    {
        auto job=std::make_shared<TransferReadJob>();
        std::thread([job,root=std::move(root),role=std::move(role),capture]{
            try{job->Report=LoadLocalReport(root,role,capture);if(role=="client")job->Link=ClientLink(job->Report);job->State=1;}
            catch(...){job->State=2;}
        }).detach();
        return job;
    }
};
struct TransferWriteJob
{
    std::atomic<int> State{0};
    fs::path Path;
    static std::shared_ptr<TransferWriteJob> Start(fs::path root,ArchiveReport own,
        uint64_t peerId,std::string peer,uint64_t serverId,std::string server)
    {
        auto job=std::make_shared<TransferWriteJob>();
        std::thread([job,root=std::move(root),own=std::move(own),peerId,
                     peer=std::move(peer),serverId,server=std::move(server)]()mutable{
            try
            {
                auto p=InspectReport(peer,"client",peerId),s=InspectReport(server,"server",serverId);
                job->Path=ExportLinkedDuo(root,own,{std::move(p),std::move(peer)},
                                              {std::move(s),std::move(server)});
                job->State=1;
            }
            catch(...){job->State=2;}
        }).detach();
        return job;
    }
};
}
