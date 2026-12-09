#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace RuntimeDiagnostics
{
// Same IDs as the current analyzer and Settings instructions. No game
// actions are dispatched by this optional, process-local manual plan.
inline constexpr std::array<std::string_view,19> ScenarioIds{
    "CONNECT","SAVE","RELOAD","NPC","CRIME_BRAWL","FOLLOWER","QUEST",
    "PERSONAL_PROGRESS","DIALOGUE_UI","DROP","WORLD","TRADE","RESCUE",
    "HOME","PERSONAL","TRAVEL","SCRIPTED_TRAVEL","TIME","PERF"
};

class GuidedPlan
{
    std::string_view Current{};
    uint32_t Attempt{};
public:
    void Reset() noexcept {Current={};Attempt=0;}
    std::string_view Active() const noexcept {return Current;}
    uint32_t Number() const noexcept {return Attempt;}
    template<class Recorder>
    bool Begin(Recorder& recorder,std::string_view id)
    {
        if(!recorder.Accepting()||!Current.empty()||Attempt==UINT32_MAX)return false;
        for(auto known:ScenarioIds)
            if(known==id)
            {
                const auto next=Attempt+1;
                const auto evidence="id="+std::string(known)+" attempt="+std::to_string(next);
                recorder.Record("scenario_begin",evidence);
                Current=known;Attempt=next;
                return true;
            }
        return false;
    }
    template<class Recorder>
    bool Finish(Recorder& recorder,std::string_view status)
    {
        if(!recorder.Accepting()||Current.empty()||
           (status!="USER_OBSERVED"&&status!="USER_REPORTED_FAIL"&&status!="NOT_RUN"&&status!="INCOMPLETE"))return false;
        recorder.Record("scenario_result","id="+std::string(Current)+" attempt="+std::to_string(Attempt)+" status="+std::string(status));
        Current={};
        return true;
    }
    template<class Recorder>
    void Problem(Recorder& recorder,std::string_view note)
    {
        if(!recorder.Accepting())return;
        if(Current.empty())recorder.Record("user_problem",note.empty()?"USER_REPORTED_FAIL":note.substr(0,960));
        else recorder.Record("scenario_problem","id="+std::string(Current)+" attempt="+std::to_string(Attempt)+
                             " note="+std::string(note.substr(0,960)));
    }
};
}
