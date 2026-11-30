#pragma once
#include "model.hpp"
#include <memory>
namespace workbench {
// Streaming Rev1 writer. Only complete, frozen forward records may be appended.
// Standard fields: SEG Rev1 tables 2/3; grouping/names are Wave3D policy.
class SegyOutputTask {
    struct State;
    std::unique_ptr<State> state_;
public:
    SegyOutputTask();
    ~SegyOutputTask();
    SegyOutputTask(const SegyOutputTask&)=delete;
    SegyOutputTask& operator=(const SegyOutputTask&)=delete;
    void begin(const RecordOutputSpec&,std::vector<std::int32_t> shot_ids,unsigned components=7);
    void append(const Record&);
    void abort(const std::string& reason="Stopped");
    bool active()const;
    bool complete()const;
    std::size_t completed_shots()const;
    std::filesystem::path directory()const;
    static void preflight(const Record&,unsigned components=7,bool require_complete=true,
                          const RecordOutputSpec& output={});
    // Probe an exclusive temporary directory; never creates a recording task.
    static void preflight_directory(const RecordOutputSpec&);
};
}
