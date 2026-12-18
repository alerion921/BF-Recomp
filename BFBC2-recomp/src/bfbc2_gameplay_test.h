#pragma once

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace rex {
class Runtime;

namespace system {
class XThread;
}
} // namespace rex

namespace bfbc2 {

class GameplayTest final {
public:
  ~GameplayTest();

  void Start(rex::Runtime *runtime, rex::system::XThread *thread);
  void Shutdown();

private:
  std::atomic<bool> started_{false};
  std::atomic<bool> stop_requested_{false};
  std::condition_variable monitor_condition_;
  std::mutex monitor_mutex_;
  std::thread monitor_thread_;
  std::thread sampler_thread_;
  std::thread memory_sampler_thread_;
  std::thread memcard_thread_;
};

} // namespace bfbc2
