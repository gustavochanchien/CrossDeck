#pragma once

#include <cstdint>
#include <string>

class SyncRequest;

// Append-only history of measured reading sessions on the SD card
// (/.crosspoint/reading_sessions.jsonl, one JSON object per line):
//   doc    32-hex sync document id      start  Unix time of the first counted page
//   secs   active reading seconds       tz     UTC offset in minutes at the start
//   from/to  whole-book progress in basis points (0..10000)
//   path   SD path of the book when read   title  book title, at most 80 bytes
//   clk    1 when stamped from the clock chip, absent when from the trusted clock
//   pages  pages read (forward turns whose dwell counted), absent when 0 or in older lines
// path and title make the file readable on its own; they are never uploaded.
// The file is never trimmed, so the full history can be uploaded to a new account.
namespace readingSessionLog {

inline constexpr char LOG_PATH[] = "/.crosspoint/reading_sessions.jsonl";

// The clock session starts are stamped from: the clock chip, which the status bar also shows, on
// readers that have one and while it holds a plausible date, else the trusted clock. 0 while
// neither is set. fromChip, when given, says whether the chip supplied the time.
int64_t clockNow(bool* fromChip = nullptr);

// The local zone's UTC offset in minutes at a Unix time, as each line's tz records it.
int utcOffsetMinutes(int64_t at);

// startFromChip: startTime came from the clock chip (clockNow() set fromChip), so the line is marked clk.
bool append(const std::string& document, const std::string& bookPath, const std::string& title, int64_t startTime,
            bool startFromChip, uint32_t seconds, uint16_t startProgressBp, uint16_t endProgressBp,
            uint16_t pagesRead = 0, uint32_t wordsRead = 0);

// Uploads sessions the configured account has not acknowledged, oldest first.
// One call sends a bounded number; the rest follow on later syncs.
bool upload(SyncRequest& sync);

}  // namespace readingSessionLog
