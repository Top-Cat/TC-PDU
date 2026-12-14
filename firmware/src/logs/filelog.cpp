#include "filelog.h"
#include "network_service.h"
#include "config.h"

#include <esp_log.h>
#include <cstring>

static const char* TAG = "filelog";

bool FileLogger::initializeCache() {
  if (cacheMutex == nullptr) {
    cacheMutex = xSemaphoreCreateMutex();
    if (cacheMutex == nullptr) {
      ESP_LOGE(TAG, "Failed to create log cache mutex");
      return false;
    }
  }

  std::vector<CachedLogFile> discoveredFiles;
  File dir = SPIFFS.open(directory);
  if (!dir) {
    ESP_LOGE(TAG, "Failed to enumerate %s", directory);
    return false;
  }

  File file = dir.openNextFile();
  while (file) {
    const char* path = file.path();
    const time_t date = dateFromPath(path);
    if (!file.isDirectory() && date != static_cast<time_t>(-1)) {
      const size_t rows = rowCount(file);
      bool found = false;
      for (CachedLogFile& entry : discoveredFiles) {
        if (entry.date == date) {
          entry.rows = rows;
          found = true;
          break;
        }
      }
      if (!found) discoveredFiles.push_back({date, rows});
    }

    file = dir.openNextFile();
  }

  if (xSemaphoreTake(cacheMutex, portMAX_DELAY) != pdTRUE) {
    ESP_LOGE(TAG, "Failed to lock log cache during initialization");
    return false;
  }
  cachedFiles.swap(discoveredFiles);
  cacheReady = true;
  xSemaphoreGive(cacheMutex);

  ESP_LOGI(TAG, "Indexed %u log files", (unsigned)cachedFiles.size());
  return true;
}

void FileLogger::process(LogProcess* state) {
  while (!network.hasTime()) delay(500);

  LogLine* msg = state->msg;

  if (msg->time < 10000000) {
    msg->time += network.getEpochMs() - millis();
  }

  rotate();

  File f = SPIFFS.open(curPath, "a");
  if (!f) {
    ESP_LOGE(TAG, "Failed to open log file %s for append", curPath);
    return;
  }

  const size_t written = f.write((uint8_t *)msg, sizeof(*msg));
  f.close();
  if (written != sizeof(*msg)) {
    ESP_LOGE(TAG, "Short write to log file %s: %u of %u bytes",
             curPath, (unsigned)written, (unsigned)sizeof(*msg));
    return;
  }

  cacheAppend(curPath);
}

void FileLogger::format() {
  if (!SPIFFS.format()) {
    ESP_LOGE(TAG, "Failed to format SPIFFS");
    return;
  }

  if (cacheReady) {
    if (xSemaphoreTake(cacheMutex, portMAX_DELAY) != pdTRUE) {
      ESP_LOGE(TAG, "Failed to lock log cache after format");
      return;
    }
    cachedFiles.clear();
    xSemaphoreGive(cacheMutex);
  }
}

size_t FileLogger::readRows(LogLine* output, time_t time, size_t startIdx, size_t maxCount) {
    char path[32];
    pathFromDate(path, sizeof(path), time);

    if (cacheReady) {
      size_t cachedRows;
      if (!cachedRowCount(time, &cachedRows) || cachedRows == 0)
        return 0;
    }

    File f = SPIFFS.open(path, "r");
    if (!f) {
      ESP_LOGE(TAG, "Failed to open log file: %s", path);
      cacheRemove(path);
      return 0;
    }

    const size_t fileRows = f.size() / sizeof(LogLine);
    if (startIdx >= fileRows) {
      f.close();
      return 0;
    }
    maxCount = min(maxCount, fileRows - startIdx);

    f.seek(startIdx * sizeof(LogLine));
    const size_t bytesRead = f.read((uint8_t *)output, maxCount * sizeof(LogLine));
    f.close();
    if (bytesRead != maxCount * sizeof(LogLine)) {
      ESP_LOGE(TAG, "Short read from log file %s: %u of %u bytes",
               path, (unsigned)bytesRead, (unsigned)(maxCount * sizeof(LogLine)));
      return bytesRead / sizeof(LogLine);
    }
    return maxCount;
}

time_t FileLogger::dateFromPath(const char* path) {
  if (path == nullptr) return static_cast<time_t>(-1);

  const char* name = std::strrchr(path, '/');
  name = name == nullptr ? path : name + 1;
  struct tm tm = {0};
  char* end = strptime(name, "%Y-%m-%d.log", &tm);
  if (end == nullptr || *end != '\0') return static_cast<time_t>(-1);
  return mktime(&tm);
}

void FileLogger::rotate() {
  const time_t now = network.getEpochTime();
  const time_t localToday = now / 86400 * 86400;
  LogConfig* lc = config.getLog();

  if (today != localToday) {
    today = localToday;
    pathFromDate(curPath, sizeof(curPath), now);

    File dir = SPIFFS.open(directory);
    File file = dir.openNextFile();

    while (file) {
      if (!file.isDirectory()) {
        const char *dateStart = file.name();
        const time_t midnight = dateFromPath(dateStart);

        if (midnight < today - lc->daysToKeep * 86400) {
          const char* path = file.path();
          if (path != nullptr && SPIFFS.remove(path)) {
            cacheRemove(path);
          }
        }
      }

      file = dir.openNextFile();
    }
  }
}

size_t FileLogger::rowCount(time_t time) {
    if (cacheReady) {
      size_t rows;
      return cachedRowCount(time, &rows) ? rows : 0;
    }

    char path[32];
    pathFromDate(path, sizeof(path), time);

    File f = SPIFFS.open(path, "r");
    if (!f) return 0;

    const size_t rows = rowCount(f);
    f.close();

    return rows;
}

size_t FileLogger::rowCount(File &logFile) {
    return logFile.size() / sizeof(LogLine);
}

size_t FileLogger::rowCount() {
  LogConfig* logConf = config.getLog();
  time_t time = network.getEpochTime();
  size_t rowCountLocal = 0;

  for (uint8_t i = 0; i < logConf->daysToKeep; i++) {
    rowCountLocal += rowCount(time - (86400 * i));
  }

  return rowCountLocal;
}

bool FileLogger::cachedRowCount(time_t time, size_t* rows) {
  char path[32];
  pathFromDate(path, sizeof(path), time);

  const time_t date = dateFromPath(path);
  if (date == static_cast<time_t>(-1)) {
    ESP_LOGE(TAG, "Invalid log path generated: %s", path);
    return false;
  }

  if (xSemaphoreTake(cacheMutex, portMAX_DELAY) != pdTRUE) {
    ESP_LOGE(TAG, "Failed to lock log cache for lookup");
    return false;
  }

  for (const CachedLogFile& entry : cachedFiles) {
    if (entry.date == date) {
      *rows = entry.rows;
      xSemaphoreGive(cacheMutex);
      return true;
    }
  }

  xSemaphoreGive(cacheMutex);
  return false;
}

void FileLogger::cacheAppend(const char* path) {
  if (!cacheReady) return;

  const time_t date = dateFromPath(path);
  if (date == static_cast<time_t>(-1)) {
    ESP_LOGE(TAG, "Invalid log path appended: %s", path);
    return;
  }

  if (xSemaphoreTake(cacheMutex, portMAX_DELAY) != pdTRUE) {
    ESP_LOGE(TAG, "Failed to lock log cache after append");
    return;
  }

  for (CachedLogFile& entry : cachedFiles) {
    if (entry.date == date) {
      entry.rows++;
      xSemaphoreGive(cacheMutex);
      return;
    }
  }

  cachedFiles.push_back({date, 1});
  xSemaphoreGive(cacheMutex);
}

void FileLogger::cacheRemove(const char* path) {
  if (!cacheReady) return;

  const time_t date = dateFromPath(path);
  if (date == static_cast<time_t>(-1)) return;

  if (xSemaphoreTake(cacheMutex, portMAX_DELAY) != pdTRUE) {
    ESP_LOGE(TAG, "Failed to lock log cache after removal");
    return;
  }

  for (auto entry = cachedFiles.begin(); entry != cachedFiles.end(); ++entry) {
    if (entry->date == date) {
      cachedFiles.erase(entry);
      break;
    }
  }

  xSemaphoreGive(cacheMutex);
}

size_t FileLogger::readRows(LogLine* output, size_t skip, size_t maxCount) {
  size_t originalMaxCount = maxCount;
  LogConfig* logConf = config.getLog();
  time_t now = network.getEpochTime();

  uint8_t idx = -1;
  while (++idx < logConf->daysToKeep) {
    time_t fileTime = now - (86400 * idx);
    size_t fileCount = rowCount(fileTime);

    if (maxCount <= 0) {
      break;
    } else if (fileCount < skip) {
      skip -= fileCount;
    } else {
      int16_t tmpIndex = max((int16_t) 0, (int16_t) (maxCount - (fileCount - skip)));
      size_t count = min(fileCount - skip, maxCount);
      uint8_t rows = readRows(&output[tmpIndex], fileTime, fileCount - skip - count, count);
      maxCount -= rows;
      skip = max((int16_t) 0, (int16_t) (skip - fileCount));
    }
  }

  return originalMaxCount - maxCount;
}

void FileLogger::pathFromDate(char *output, size_t size, time_t time) {
  struct tm *ptm = gmtime(&time);

  char buffer[32];
  strftime(buffer, sizeof(buffer), "%F", ptm);
  snprintf(output, size, pathFormat, directory, buffer);
}

///// Global object

FileLogger fileLog;
