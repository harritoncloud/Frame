#pragma once
#include "engine.h"

// Numbers, dates and messages the way a person reads them.
std::wstring sizeText(uint64_t bytes);        // 1.3 GB
std::wstring lengthText(int64_t ms);          // 3:00, 1:02:03
std::wstring spanText(int seconds);           // 30 s, 3 min
std::wstring dateText(uint64_t fileTime);     // Today, 21:43
std::wstring shortDate(uint64_t fileTime);    // 21:43, Dec 24, 2025

struct Message {
    enum Kind { Done, Recording, Replay, Picture, Microphone, Warning } kind = Done;
    std::wstring title, detail;
    std::wstring path;  // the file it is about
    enum Topic { Always, OfRecording, OfReplay, OfShots, OfMicrophone } topic = Always;  // what the user may not want to hear of
    bool turns = false;  // its symbol turns once
    double seconds = 0;  // how long it stays, 0: as the user has chosen
    bool same = false;   // the one that is there only gets new words
};
Message describe(const EngineEvent& event);
// The engine gives its reasons in English for the log. This is what the user reads.
std::wstring explain(const std::string& reason, DWORD error);
