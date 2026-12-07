#include "engine/context_ai_windows.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <condition_variable>
#include <filesystem>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

namespace mozc::engine {
namespace {

using Rank = unsigned(__cdecl*)(const char*, const char*, const char*,
                                const char* const*, unsigned);
struct Work {
  std::string left, reading;
  std::vector<std::string> words;
  ContextAiResult result;
  bool done = false;
};
struct Native {
  HMODULE library = nullptr;
  Rank rank = nullptr;
  std::string model;
  Native() {
    wchar_t exe[32768];
    const DWORD n = GetModuleFileNameW(nullptr, exe, 32768);
    if (n == 0 || n >= 32768) return;
    const std::filesystem::path image(std::wstring(exe, n));
    if (_wcsicmp(image.filename().c_str(), L"mozc_server.exe") != 0) return;
    const auto dir = image.parent_path();
    if (!dir.is_absolute()) return;
    const auto dll = dir / L"mozc_date_context_ai.dll";
    const auto model_path = dir / L"mozc_date_context_small.gguf";
    std::error_code error;
    if (!std::filesystem::is_regular_file(model_path, error) || error) return;
    auto utf8 = model_path.u8string();
    model.assign(utf8.begin(), utf8.end());
    library = LoadLibraryExW(dll.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (library) {
      rank = reinterpret_cast<Rank>(
          GetProcAddress(library, "MozcDateRankContextV2"));
    }
  }
  // Keep the DLL mapped until process exit, including its thread-local teardown.
};

class Worker {
 public:
  Worker() : thread_([this] { Run(); }) {}
  ~Worker() {
    {
      std::lock_guard guard(mutex_);
      stop_ = true;
    }
    cv_.notify_all();
    thread_.join();
  }
  ContextAiResult Submit(std::shared_ptr<Work> w, std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    std::unique_lock lock(mutex_, std::try_to_lock);
    if (!lock.owns_lock() || busy_ || stop_) return {ContextAiDiagnostic::kBusy};
    busy_ = true;
    slot_ = w;
    cv_.notify_all();
    if (!cv_.wait_until(lock, deadline, [&] { return w->done; }) ||
        std::chrono::steady_clock::now() > deadline) {
      return {ContextAiDiagnostic::kTimeout};
    }
    return w->result;
  }

 private:
  void Run() {
    std::unique_ptr<Native> native;
    for (;;) {
      std::shared_ptr<Work> w;
      {
        std::unique_lock lock(mutex_);
        cv_.wait(lock, [&] { return slot_ || stop_; });
        if (stop_) return;
        w = std::move(slot_);
      }
      ContextAiResult result;
      try {
        if (!native) native = std::make_unique<Native>();
        if (native->rank) {
          std::vector<const char*> words;
          for (const auto& word : w->words) words.push_back(word.c_str());
          const unsigned index = native->rank(native->model.c_str(), w->left.c_str(),
              w->reading.c_str(), words.data(), static_cast<unsigned>(words.size()));
          if (index < words.size()) {
            result = {index ? ContextAiDiagnostic::kReranked
                            : ContextAiDiagnostic::kUnchanged,
                      index};
          }
        }
      } catch (...) {
        result = {};
      }
      {
        std::lock_guard lock(mutex_);
        w->result = result;
        w->done = true;
        busy_ = false;
      }
      cv_.notify_all();
    }
  }

  std::mutex mutex_;
  std::condition_variable cv_;
  bool busy_ = false;
  bool stop_ = false;
  std::shared_ptr<Work> slot_;
  std::thread thread_;
};
}  // namespace

ContextAiResult RankContextWithDeadline(std::string left, std::string reading,
                                  std::vector<std::string> words,
                                  std::chrono::milliseconds timeout) {
  if (timeout.count() <= 0) return {};
  try {
    static Worker worker;
    auto w = std::make_shared<Work>();
    w->left = std::move(left);
    w->reading = std::move(reading);
    w->words = std::move(words);
    return worker.Submit(std::move(w), timeout);
  } catch (...) {
    return {};
  }
}
}  // namespace mozc::engine
#else
namespace mozc::engine {
ContextAiResult RankContextWithDeadline(std::string, std::string,
                                  std::vector<std::string>,
                                  std::chrono::milliseconds) { return {}; }
}  // namespace mozc::engine
#endif
