// Device half of ReadingStats: the SD log, the clock and the goal setting.
// Kept apart from ReadingStats.cpp so the host tests build without the HAL.
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>

#include "CrossPointSettings.h"
#include "ReadingStats.h"
#include "sync/ReadingSessionLog.h"

namespace readingstats {
namespace {
// Before this the clock was never set (ReadingSessionLog's MIN_START).
constexpr int64_t MIN_CLOCK = 946684800;

int readFile(void* context, char* buffer, const size_t size) {
  return static_cast<HalFile*>(context)->read(buffer, size);
}
}  // namespace

bool loadFromSd(Summary& out, std::unique_ptr<Accumulator>* outAccumulator) {
  out = Summary{};
  if (outAccumulator) outAccumulator->reset();
  Params params;
  params.goalMinutes = goalMinutesForIndex(SETTINGS.readingGoal);
  const int64_t now = readingSessionLog::clockNow();
  if (now >= MIN_CLOCK) params.today = epochDay(now, readingSessionLog::utcOffsetMinutes(now));

  // Heap, not stack: the accumulator's day and book tables are about 3 KB.
  auto accumulator = makeUniqueNoThrow<Accumulator>(params);
  const auto buffer = makeUniqueNoThrow<char[]>(LINE_BUFFER_BYTES);
  if (!accumulator || !buffer) {
    LOG_ERR("STATS", "OOM: reading stats summary");
    return false;
  }

  if (Storage.exists(readingSessionLog::LOG_PATH)) {
    HalFile file = Storage.open(readingSessionLog::LOG_PATH);
    if (!file) {
      LOG_ERR("STATS", "Failed to open the reading session log");
      return false;
    }
    const size_t lines = feedLines(*accumulator, &readFile, &file, buffer.get(), LINE_BUFFER_BYTES);
    file.close();
    LOG_DBG("STATS", "Summarized %u log lines", static_cast<unsigned>(lines));
  }
  accumulator->finish(out);
  if (out.skippedLines > 0) LOG_INF("STATS", "Skipped %u malformed log lines", static_cast<unsigned>(out.skippedLines));
  if (outAccumulator) {
    accumulator->releaseParser();
    *outAccumulator = std::move(accumulator);
  }
  return true;
}

}  // namespace readingstats
