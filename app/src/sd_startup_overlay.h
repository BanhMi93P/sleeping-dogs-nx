#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <rex/rex_app.h>
#include <rex/ui/imgui_dialog.h>

struct ImGuiIO;

namespace rex::ui {
class ImmediateDrawer;
class ImmediateTexture;
}  // namespace rex::ui

namespace sd {

class SdStartupDialog final : public rex::ui::ImGuiDialog {
 public:
  SdStartupDialog(rex::ui::ImGuiDrawer* drawer,
                  std::function<rex::ui::ImmediateDrawer*()> immediate_drawer);
  ~SdStartupDialog() override;

  void Begin(const rex::PathConfig& defaults,
             std::function<void(rex::PathConfig)> on_done);
  void Stop();

  bool WantsFrame() const override {
    return stage_ == Stage::kStartup || stage_ == Stage::kInstalling;
  }

 protected:
  void OnDraw(ImGuiIO& io) override;

 private:
  enum class Stage {
    kIdle,
    kStartup,
    kInstalling,
    kDone,
  };

  struct QueuedPackage {
    std::filesystem::path src_path;
    std::filesystem::path rel_path;
    std::string filename;
    std::string display_name;
    std::u16string display_name_u16;
    bool from_update_dir = false;
    bool is_stfs = false;
    uint32_t title_id = 0;
    uint32_t media_id = 0;
    uint32_t content_type = 0;
    uint64_t payload_bytes = 0;
  };

  void ScanQueuedPackages();
  void EnterInstallingStage();
  void InstallWorker();
  void FinishAndResume();

  void DrawStartup(ImGuiIO& io);
  void DrawInstalling(ImGuiIO& io);

  std::function<rex::ui::ImmediateDrawer*()> immediate_drawer_;
  rex::PathConfig paths_{};
  std::function<void(rex::PathConfig)> on_done_;

  Stage stage_ = Stage::kIdle;

  // Stage 1: 3-second startup splash (startup.png)
  std::unique_ptr<rex::ui::ImmediateTexture> startup_tex_;
  bool startup_tex_tried_ = false;
  std::chrono::steady_clock::time_point startup_start_time_{};
  bool startup_timer_started_ = false;

  // Stage 2: Raw Update & DLC installer (installer.jpg)
  std::vector<QueuedPackage> queue_;
  std::vector<std::filesystem::path> scanned_dirs_;
  std::thread installer_thread_;
  std::atomic<bool> stop_requested_{false};
  std::atomic<bool> install_finished_{false};
  std::atomic<uint64_t> bytes_done_{0};
  std::atomic<uint64_t> bytes_total_{1};
  std::atomic<int> pkg_index_{0};
  std::atomic<int> pkg_count_{0};
  std::mutex status_mtx_;
  std::string status_title_ = "Preparing Update & DLC installer...";
  std::string status_detail_ = "Scanning update and dlc folders...";
  std::unique_ptr<rex::ui::ImmediateTexture> installing_tex_;
  bool installing_tex_tried_ = false;
};

}  // namespace sd
