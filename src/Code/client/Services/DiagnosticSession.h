#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <cstdint>

namespace RuntimeDiagnostics
{
inline bool Relevant(std::string_view s)
{
    for (auto prefix : {"STM campaign ", "STM client campaign storage:",
        "STM checkpoint ", "STM exact ESS checkpoint ",
        "STM save load ", "STM native ContainerMenu ",
        "STM drop:", "STM drop observed:", "STM drop relay:",
        "STM drop receive:", "STM drop receive blocked:", "STM drop check:", "STM pickup check:",
        "STM pickup retire:", "STM native trade ", "STM rescue ", "Remote life state actor ", "Sending death state ", "Applying death state ",
        "Trade recovery conflict", "Trade receipt ", "Rescue receipt ",
        "Trade: engine could not recreate item properties",
        "STM could not load local quest recovery witnesses",
        "STM could not queue quest item receipt",
        "STM pending quest item receipt capacity reached",
        "Campaign replica initialization/poll failed",
        "Campaign replica refused server history",
        "Campaign replica import failed",
        "STM deferred guest save failed",
        "STM physical stage observation timed out", "STM quest ", "STM estate door ", "STM npc trace:",
        "Quest start/stop event:", "Quest stage event:", "Remote quest ",
        "Held quest ", "Failed to update the client quest state",
        "Failed to find quest, base id:", "Brawl stage ", "Party dialogue topic ",
        "Co-op encounter ", "Rebuilt stuck co-op actor model ",
        "Keeping actor ", "Declined ownership of actor ",
        "Gained ownership of actor ", "Actor ", 
        "STM: eligible shared sleep", "STM: local sleep-effect dispatch failed",
        "STM rest admission unavailable",
        "STM: residential NPC recovery conflict", "STM room replacement dispatch failed",
        "STM city house ", "STM TIF operation ", "STM could not dispatch native city home",
        "VectoredExceptionHandler: crash occurred",
        "VectoredExceptionHandler: exception code", "Disconnected from server"})
        if (s.starts_with(prefix)) return true;
    return false;
}
inline std::string Clean(std::string_view s)
{
    std::string out(s.substr(0,4096));
    for(auto& c:out) if(c=='\t'||c=='\n'||c=='\r'||c=='\0') c=' ';
    return out;
}
inline int64_t Now()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}
// Only copies diagnostic evidence. No game state, network calls or ESS access.
// Start/Stop run on the control thread, producers may run on any thread.
class Session
{
    std::mutex Control, Mutex;
    std::condition_variable Changed;
    std::deque<std::string> Rows;
    std::thread Writer;
    std::atomic_bool Active{}, Failed{};
    bool Closing{};
    uint64_t Lost{};
    void Run(std::ofstream out) noexcept
    {
        try
        {
            std::unique_lock lock(Mutex);
            for(;;)
            {
                Changed.wait(lock,[&]{return Closing||!Rows.empty();});
                if(Rows.empty()&&Closing)
                {
                    const auto lost=Lost;
                    lock.unlock();
                    out<<Now()<<"\tEND\tlost="<<lost<<";io_error="<<Failed.load()<<"\n";
                    out.flush();
                    if(!out)Failed=true;
                    return;
                }
                auto row=std::move(Rows.front());Rows.pop_front();
                lock.unlock();
                out<<row;out.flush();
                if(!out)Failed=true;
                lock.lock();
            }
        }
        catch(...){Failed=true;}
    }
public:
    ~Session(){Stop();}
    bool Running()const noexcept{return Active.load();}
    std::filesystem::path Start(const std::filesystem::path& root,std::string_view build) noexcept
    {
        try
        {
            std::lock_guard control(Control);
            std::lock_guard lock(Mutex);
            if(Active||Writer.joinable()||!root.is_absolute())return {};
            std::filesystem::create_directories(root);
            const auto time=std::to_string(Now());
            std::filesystem::path dir;
            for(unsigned n=0;n<100;++n)
            {
                auto p=root/("session-"+time+"-"+std::to_string(n));
                if(std::filesystem::create_directory(p)){dir=std::move(p);break;}
            }
            if(dir.empty())return {};
            auto report=dir/"Report.tsv";
            std::ofstream out(report,std::ios::binary);
            if(!out)return {};
            out<<"unix_ms\tstage\tevidence\n"<<Now()<<"\tBEGIN\tbuild="<<Clean(build)<<"\n";
            out.flush();
            if(!out)return {};
            std::ifstream in(report,std::ios::binary);std::string line;
            if(!std::getline(in,line)||line!="unix_ms\tstage\tevidence")return {};
            in.close();
            Closing=false;Lost=0;Failed=false;Rows.clear();
            Writer=std::thread([this,out=std::move(out)]()mutable{Run(std::move(out));});
            Active=true;
            return report;
        }
        catch(...){return {};}
    }
    void Record(std::string_view stage,std::string_view evidence) noexcept
    {
        if(!Active.load())return;
        try
        {
            auto row=std::to_string(Now())+"\t"+Clean(stage)+"\t"+Clean(evidence)+"\n";
            std::lock_guard lock(Mutex);
            if(!Active||Closing)return;
            if(Rows.size()>=4096){++Lost;return;}
            Rows.push_back(std::move(row));Changed.notify_one();
        }
        catch(...){Failed=true;}
    }
    bool Stop() noexcept
    {
        try
        {
            std::lock_guard control(Control);
            {std::lock_guard lock(Mutex);
             if(!Writer.joinable())return !Failed;
             Active=false;Closing=true;Changed.notify_one();}
            Writer.join();
            return !Failed&&!Lost;
        }
        catch(...){return false;}
    }
};
// Intentionally process-lifetime: spdlog can retain a sink during shutdown.
inline Session& Recorder(){static auto* instance=new Session;return *instance;}
}
