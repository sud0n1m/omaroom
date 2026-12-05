#pragma once
#include "meetinglist.h"
namespace omaroom {
struct MeetingCache {
  std::vector<MeetingEntry> entries;
  QString pmi, personalUrl;
};
MeetingCache readMeetingCache();
bool writeMeetingCache(const MeetingCache& cache);
void removeMeetingCache();
}
