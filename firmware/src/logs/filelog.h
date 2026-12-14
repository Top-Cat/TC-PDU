#ifndef filelog_h
#define filelog_h

#include <FS.h>
#include <SPIFFS.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <vector>
#include "logs.h"

class FileLogger {
  public:
    bool initializeCache();
    void process(LogProcess* msg);
    void format();

    size_t rowCount();
    size_t readRows(LogLine* output, size_t startIdx, size_t maxCount);

    size_t rowCount(time_t time);
    size_t readRows(LogLine* output, time_t date, size_t startIdx, size_t maxCount);
  private:
    struct CachedLogFile {
      time_t date;
      size_t rows;
    };

    void rotate();
    size_t rowCount(File &logFile);
    bool cachedRowCount(time_t time, size_t* rows);
    void cacheAppend(const char* path);
    void cacheRemove(const char* path);

    time_t today;
    char curPath[32] = "";
    SemaphoreHandle_t cacheMutex = nullptr;
    bool cacheReady = false;
    std::vector<CachedLogFile> cachedFiles;

    static void pathFromDate(char* output, size_t size, time_t time);
    static time_t dateFromPath(const char* path);

    static constexpr const char* directory = "/logs";
    static constexpr const char* pathFormat = "%s/%s.log";
};

extern FileLogger fileLog;

#endif
