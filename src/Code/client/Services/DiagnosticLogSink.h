#pragma once
#include <DiagnosticSession.h>
#include <spdlog/sinks/base_sink.h>
namespace RuntimeDiagnostics
{
class LogSink final : public spdlog::sinks::base_sink<std::mutex>
{
protected:
    void sink_it_(const spdlog::details::log_msg& message) override
    {
        auto& recorder=Recorder();
        if(!recorder.Accepting())return;
        const std::string_view payload(message.payload.data(),message.payload.size());
        if(Relevant(payload))recorder.Record("native",payload);
    }
    void flush_() override {}
};
}
