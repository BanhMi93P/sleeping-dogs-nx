#include "sd_startup_overlay.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <queue>
#include <system_error>

#include <fmt/format.h>
#include <imgui.h>

#include <rex/filesystem.h>
#include <rex/filesystem/devices/stfs_container_device.h>
#include <rex/filesystem/entry.h>
#include <rex/filesystem/file.h>
#include <rex/logging.h>
#include <rex/platform.h>
#include <rex/string.h>
#include <rex/system/xam/content_device.h>
#include <rex/system/xam/content_manager.h>
#include <rex/ui/image_decode.h>
#include <rex/ui/imgui_drawer.h>
#include <rex/ui/immediate_drawer.h>

#include "renut_engine/gpu/overlay/overlay_drawer.h"
#include "sd_assets_paths.h"

#if (defined(__GNUC__) || defined(__clang__)) && !defined(_WIN32)
__asm__(".section .rodata\n"
        ".balign 16\n"
        ".global g_sd_startup_png_start\n"
        "g_sd_startup_png_start:\n"
        ".incbin \"" SD_STARTUP_PNG_PATH "\"\n"
        ".global g_sd_startup_png_end\n"
        "g_sd_startup_png_end:\n"
        ".balign 16\n"
        ".global g_sd_installer_jpg_start\n"
        "g_sd_installer_jpg_start:\n"
        ".incbin \"" SD_INSTALLER_JPG_PATH "\"\n"
        ".global g_sd_installer_jpg_end\n"
        "g_sd_installer_jpg_end:\n"
        ".previous\n");
extern "C" {
extern const uint8_t g_sd_startup_png_start[];
extern const uint8_t g_sd_startup_png_end[];
extern const uint8_t g_sd_installer_jpg_start[];
extern const uint8_t g_sd_installer_jpg_end[];
}
#else
static const uint8_t g_sd_startup_png_start[1] = {0};
static const uint8_t *const g_sd_startup_png_end = g_sd_startup_png_start;
static const uint8_t g_sd_installer_jpg_start[1] = {0};
static const uint8_t *const g_sd_installer_jpg_end = g_sd_installer_jpg_start;
#endif

namespace sd {

namespace fs = std::filesystem;

namespace {

constexpr uint32_t kSdTitleId = 0x53510811u;
constexpr uint32_t kSdMediaId = 0x6364795Cu;
constexpr uint32_t kContentTypeMarketplace = 0x00000002u;
constexpr uint32_t kContentTypeTitleUpdate = 0x000B0000u;
constexpr uint64_t kStartupDurationMs = 3000;
constexpr const char kProfileFolder[] = "0000000000000000";
constexpr const char kTitleFolder[] = "53510811";
constexpr const char kContentTypeFolder[] = "00000002";

fs::path SanitizePath(fs::path p) {
#if defined(__SWITCH__)
  std::string s = rex::path_to_utf8(p);
  if (s.rfind("sdmc:/", 0) == 0) {
    p = rex::to_path(s.substr(5));
  }
#endif
  return p;
}

std::string NormalizeKey(const fs::path &p) {
  std::error_code kec;
  fs::path c = fs::weakly_canonical(p, kec);
  std::string s = rex::path_to_utf8(kec ? p.lexically_normal() : c);
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char ch) { return char(std::tolower(ch)); });
  while (s.size() > 1 && (s.back() == '/' || s.back() == '\\')) {
    s.pop_back();
  }
  return s;
}

std::string LowerAscii(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char ch) { return char(std::tolower(ch)); });
  return s;
}

bool IsAllowedLooseUpdateFile(const fs::path &path) {
  const std::string ext = LowerAscii(rex::path_to_utf8(path.extension()));
  return ext == ".xexp" || ext == ".big" || ext == ".bix";
}

uint32_t LoadBe32(const uint8_t *p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
         (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

bool ProbeStfsPackage(const fs::path &path, uint32_t &out_title_id,
                      uint32_t &out_media_id, uint32_t &out_content_type,
                      std::string &out_display_utf8,
                      std::u16string &out_display_u16) {
  out_title_id = 0;
  out_media_id = 0;
  out_content_type = 0;
  out_display_utf8.clear();
  out_display_u16.clear();

  FILE *f = rex::filesystem::OpenFile(path, "rb");
  if (!f) {
    return false;
  }
  std::array<uint8_t, 0x520> hdr{};
  const size_t n = std::fread(hdr.data(), 1, hdr.size(), f);
  std::fclose(f);
  if (n < 0x500) {
    return false;
  }
  const std::string_view magic(reinterpret_cast<const char *>(hdr.data()), 4);
  if (magic != "LIVE" && magic != "PIRS" && magic != "CON ") {
    return false;
  }
  out_content_type = LoadBe32(hdr.data() + 0x344);
  out_media_id = LoadBe32(hdr.data() + 0x354);
  out_title_id = LoadBe32(hdr.data() + 0x360);
  for (size_t i = 0; i < 64; ++i) {
    const uint8_t *c = hdr.data() + 0x411 + i * 2;
    const uint16_t ch = uint16_t((c[0] << 8) | c[1]);
    if (ch == 0) {
      break;
    }
    out_display_u16.push_back(char16_t(ch));
  }
  if (!out_display_u16.empty()) {
    out_display_utf8 = rex::string::to_utf8(out_display_u16);
  }
  return true;
}

bool WriteContentHeaderFileDirect(
    const fs::path &user_data_root,
    const rex::system::xam::XCONTENT_AGGREGATE_DATA &data,
    uint32_t license_mask) {
  const fs::path header_dir = user_data_root / kProfileFolder / kTitleFolder /
                              "Headers" / kContentTypeFolder;
  std::error_code ec;
  fs::create_directories(header_dir, ec);
  if (ec) {
    return false;
  }
  const fs::path header_path = header_dir / (data.file_name() + ".header");
  FILE *file = rex::filesystem::OpenFile(header_path, "wb");
  if (!file) {
    return false;
  }
  bool ok = std::fwrite(&data, 1, sizeof(data), file) == sizeof(data);
  if (ok && license_mask != 0) {
    ok = std::fwrite(&license_mask, 1, sizeof(license_mask), file) ==
         sizeof(license_mask);
  }
  if (std::fclose(file) != 0) {
    ok = false;
  }
  return ok;
}

void DrawAspectImage(ImDrawList *dl, rex::ui::ImmediateTexture *tex,
                     const std::pair<float, float> dst_size) {
  if (!tex) {
    return;
  }
  const float W = dst_size.first;
  const float H = dst_size.second;
  ImVec2 p0(0.0f, 0.0f), p1(W, H);
  // Images are authored at 16:9; stretch cleanly to full screen if nearly 16:9,
  // else letterbox.
  constexpr float kSrcAspect = 16.0f / 9.0f;
  const float dst_aspect = W / H;
  if (std::abs(dst_aspect - kSrcAspect) > 0.05f) {
    if (dst_aspect > kSrcAspect) {
      const float draw_w = H * kSrcAspect;
      p0.x = (W - draw_w) * 0.5f;
      p1.x = p0.x + draw_w;
    } else {
      const float draw_h = W / kSrcAspect;
      p0.y = (H - draw_h) * 0.5f;
      p1.y = p0.y + draw_h;
    }
  }
  dl->AddImage(reinterpret_cast<ImTextureID>(tex), p0, p1);
}

bool HasInstalledUpdateXexp(const fs::path &update_dir) {
  std::error_code ec;
  if (update_dir.empty() || !fs::is_directory(update_dir, ec)) {
    return false;
  }
  ec.clear();
  if (fs::is_regular_file(update_dir / "default.xexp", ec)) {
    return true;
  }
  ec.clear();
  return fs::is_regular_file(update_dir / "DEFAULT.XEXP", ec);
}

} // namespace

SdStartupDialog::SdStartupDialog(
    rex::ui::ImGuiDrawer *drawer,
    std::function<rex::ui::ImmediateDrawer *()> immediate_drawer)
    : rex::ui::ImGuiDialog(drawer),
      immediate_drawer_(std::move(immediate_drawer)) {}

SdStartupDialog::~SdStartupDialog() { Stop(); }

void SdStartupDialog::Stop() {
  stop_requested_.store(true, std::memory_order_release);
  if (installer_thread_.joinable()) {
    installer_thread_.join();
  }
  startup_tex_.reset();
  installing_tex_.reset();
  if (stage_ == Stage::kStartup || stage_ == Stage::kInstalling) {
    rex::ui::SetGameInputBlocked(false);
    stage_ = Stage::kDone;
  }
}

void SdStartupDialog::Begin(const rex::PathConfig &defaults,
                            std::function<void(rex::PathConfig)> on_done) {
  Stop();
  stop_requested_.store(false, std::memory_order_release);
  install_finished_.store(false, std::memory_order_release);
  startup_timer_started_ = false;
  startup_tex_tried_ = false;
  installing_tex_tried_ = false;

  paths_ = defaults;
  paths_.user_data_root = SanitizePath(paths_.user_data_root);
  on_done_ = std::move(on_done);

  rex::ui::SetGameInputBlocked(true);

  ScanQueuedPackages();
  stage_ = Stage::kStartup;
}

void SdStartupDialog::ScanQueuedPackages() {
  queue_.clear();
  scanned_dirs_.clear();

  std::error_code ec;
  const fs::path exe_dir = SanitizePath(rex::filesystem::GetExecutableFolder());
  const fs::path user_dir =
      paths_.user_data_root.empty() ? exe_dir : paths_.user_data_root;
  const fs::path installed_update_dir = user_dir / "update";
  const std::string installed_update_key = NormalizeKey(installed_update_dir);

  // Ensure default drop folders exist next to the executable for users.
  fs::create_directories(exe_dir / "update", ec);
  ec.clear();
  fs::create_directories(exe_dir / "dlc", ec);
  ec.clear();

  struct Candidate {
    fs::path dir;
    bool is_update;
  };
  std::vector<Candidate> candidates = {
      {exe_dir / "update", true},
      {exe_dir / "Update", true},
      {exe_dir / "dlc", false},
      {exe_dir / "DLC", false},
  };
  if (!paths_.game_data_root.empty()) {
    candidates.push_back(
        {SanitizePath(paths_.game_data_root) / "update", true});
    candidates.push_back(
        {SanitizePath(paths_.game_data_root) / "Update", true});
  }
  if (user_dir != exe_dir) {
    candidates.push_back({user_dir / "dlc", false});
    candidates.push_back({user_dir / "DLC", false});
  }
#if defined(__SWITCH__)
  candidates.push_back({fs::path("/switch/Sleeping_Dogs-nx/update"), true});
  candidates.push_back({fs::path("/switch/Sleeping_Dogs-nx/Update"), true});
  candidates.push_back({fs::path("/switch/Sleeping_Dogs-nx/dlc"), false});
  candidates.push_back({fs::path("/switch/Sleeping_Dogs-nx/DLC"), false});
#endif

  std::vector<std::string> seen_dirs;
  std::vector<QueuedPackage> update_items;
  std::vector<QueuedPackage> dlc_items;

  for (const auto &cand : candidates) {
    if (!fs::is_directory(cand.dir, ec)) {
      ec.clear();
      continue;
    }
    const std::string key = NormalizeKey(cand.dir);
    // Never scan the installed user_data/update directory as a raw drop source.
    if (cand.is_update && key == installed_update_key) {
      continue;
    }
    if (std::find(seen_dirs.begin(), seen_dirs.end(), key) != seen_dirs.end()) {
      continue;
    }
    seen_dirs.push_back(key);
    scanned_dirs_.push_back(cand.dir);

    for (fs::recursive_directory_iterator
             it(cand.dir, fs::directory_options::skip_permission_denied, ec),
         end;
         it != end && !ec; it.increment(ec)) {
      if (!it->is_regular_file(ec)) {
        ec.clear();
        continue;
      }
      const fs::path p = it->path();
      const std::string fname = rex::path_to_utf8(p.filename());
      if (fname.empty() || fname[0] == '.' || fname == "installed.txt") {
        continue;
      }
      const uintmax_t fsize = fs::file_size(p, ec);
      if (ec || fsize == 0) {
        ec.clear();
        continue;
      }

      QueuedPackage item;
      item.src_path = p;
      item.rel_path = fs::relative(p, cand.dir, ec);
      if (ec || item.rel_path.empty()) {
        ec.clear();
        item.rel_path = p.filename();
      }
      item.filename = fname;
      item.from_update_dir = cand.is_update;
      item.display_name = fname;
      item.display_name_u16 = rex::path_to_utf16(p.filename());
      item.payload_bytes = uint64_t(fsize);

      if (cand.is_update) {
        update_items.push_back(std::move(item));
      } else {
        dlc_items.push_back(std::move(item));
      }
    }
    ec.clear();
  }

  auto by_name = [](const QueuedPackage &a, const QueuedPackage &b) {
    return a.filename < b.filename;
  };
  std::sort(update_items.begin(), update_items.end(), by_name);
  std::sort(dlc_items.begin(), dlc_items.end(), by_name);

  queue_.reserve(update_items.size() + dlc_items.size());
  for (auto &u : update_items) {
    queue_.push_back(std::move(u));
  }
  for (auto &d : dlc_items) {
    queue_.push_back(std::move(d));
  }
}

void SdStartupDialog::EnterInstallingStage() {
  startup_tex_.reset();
  bytes_done_.store(0, std::memory_order_release);
  bytes_total_.store(1, std::memory_order_release);
  pkg_index_.store(0, std::memory_order_release);
  pkg_count_.store(int(queue_.size()), std::memory_order_release);
  install_finished_.store(false, std::memory_order_release);
  {
    std::lock_guard lock(status_mtx_);
    status_title_ = "Preparing Update & DLC Installer...";
    status_detail_ = "Scanning update and dlc folders...";
  }
  stage_ = Stage::kInstalling;
  installer_thread_ = std::thread([this] { InstallWorker(); });
}

void SdStartupDialog::InstallWorker() {
  const fs::path exe_dir = SanitizePath(rex::filesystem::GetExecutableFolder());
  const fs::path user_root =
      paths_.user_data_root.empty() ? exe_dir : paths_.user_data_root;
  const fs::path installed_update_dir = user_root / "update";

  {
    std::lock_guard lock(status_mtx_);
    status_title_ = "Scanning Update & DLC Packages...";
    status_detail_ = "Validating Title Update and DLC containers...";
  }

  // Pass 1: probe packages and compute exact payload byte count.
  uint64_t total_bytes = 0;
  for (size_t i = 0; i < queue_.size(); ++i) {
    if (stop_requested_.load(std::memory_order_acquire)) {
      return;
    }
    QueuedPackage &pkg = queue_[i];
    pkg.is_stfs = ProbeStfsPackage(pkg.src_path, pkg.title_id, pkg.media_id,
                                   pkg.content_type, pkg.display_name,
                                   pkg.display_name_u16);
    if (auto hdr = rex::filesystem::StfsContainerDevice::ReadPackageHeader(
            pkg.src_path)) {
      pkg.is_stfs = true;
      pkg.title_id = uint32_t(hdr->metadata.execution_info.title_id);
      pkg.media_id = uint32_t(hdr->metadata.execution_info.media_id);
      pkg.content_type =
          static_cast<uint32_t>(static_cast<rex::filesystem::XContentType>(
              hdr->metadata.content_type));
    }
    if (pkg.display_name.empty()) {
      pkg.display_name = pkg.filename;
    }
    if (pkg.display_name_u16.empty()) {
      pkg.display_name_u16 = rex::path_to_utf16(pkg.src_path.filename());
    }

    if (pkg.is_stfs) {
      if (pkg.title_id != 0 && pkg.title_id != kSdTitleId) {
        REXLOG_WARN("[Installer] Skipping {} ({}) for foreign TitleID {:08X}",
                    pkg.filename, pkg.display_name, pkg.title_id);
        pkg.payload_bytes = 0;
        continue;
      }
      if (pkg.content_type == kContentTypeTitleUpdate) {
        if (pkg.media_id != 0 && pkg.media_id != kSdMediaId) {
          REXLOG_WARN("[Installer] Skipping Title Update {} ({}) with "
                      "mismatched MediaID {:08X} (expected {:08X})",
                      pkg.filename, pkg.display_name, pkg.media_id, kSdMediaId);
          pkg.payload_bytes = 0;
          continue;
        }
      } else if (pkg.content_type != kContentTypeMarketplace) {
        REXLOG_WARN("[Installer] Skipping {} ({}) with unsupported STFS "
                    "content type {:08X}",
                    pkg.filename, pkg.display_name, pkg.content_type);
        pkg.payload_bytes = 0;
        continue;
      }

      auto device = std::make_unique<rex::filesystem::StfsContainerDevice>(
          "", pkg.src_path);
      if (device->Initialize()) {
        uint64_t pkg_sum = 0;
        if (auto *root = device->ResolvePath("")) {
          std::queue<rex::filesystem::Entry *> q;
          q.push(root);
          while (!q.empty()) {
            auto *e = q.front();
            q.pop();
            for (auto &c : e->children()) {
              q.push(c.get());
            }
            if ((e->attributes() & rex::filesystem::kFileAttributeDirectory) ==
                0) {
              pkg_sum += uint64_t(e->size());
            }
          }
        }
        pkg.payload_bytes = std::max<uint64_t>(pkg_sum, 1);
      } else {
        REXLOG_ERROR("[Installer] Failed to mount STFS package {}",
                     pkg.filename);
        pkg.payload_bytes = 0;
      }
    } else if (pkg.from_update_dir) {
      if (!IsAllowedLooseUpdateFile(pkg.src_path)) {
        REXLOG_WARN("[Installer] Ignoring unrelated file in update folder: {}",
                    pkg.filename);
        pkg.payload_bytes = 0;
      }
    } else {
      REXLOG_WARN("[Installer] Ignoring non-STFS file in dlc folder: {}",
                  pkg.filename);
      pkg.payload_bytes = 0;
    }

    total_bytes += pkg.payload_bytes;
  }

  if (total_bytes == 0) {
    REXLOG_INFO(
        "[Installer] No valid Title Update or DLC packages to install.");
    install_finished_.store(true, std::memory_order_release);
    return;
  }

  bytes_total_.store(total_bytes, std::memory_order_release);

  constexpr size_t kChunkSize = 2 * 1024 * 1024;
  std::vector<uint8_t> copy_buf(kChunkSize);
  std::error_code ec;

  // Pass 2: extract/copy with byte-accurate progress, then delete installed raw
  // source files.
  for (size_t i = 0; i < queue_.size(); ++i) {
    if (stop_requested_.load(std::memory_order_acquire)) {
      return;
    }
    const QueuedPackage &pkg = queue_[i];
    pkg_index_.store(int(i + 1), std::memory_order_release);

    if (pkg.payload_bytes == 0) {
      continue;
    }

    const bool is_update =
        pkg.from_update_dir || (pkg.content_type == kContentTypeTitleUpdate);
    {
      std::lock_guard lock(status_mtx_);
      status_title_ = is_update ? "Installing Title Update..."
                                : "Installing DLC Content...";
      status_detail_ = fmt::format("[{}/{}] Preparing {}...", i + 1,
                                   queue_.size(), pkg.display_name);
    }

    bool pkg_ok = true;

    if (pkg.is_stfs) {
      auto device = std::make_unique<rex::filesystem::StfsContainerDevice>(
          "", pkg.src_path);
      if (!device->Initialize()) {
        REXLOG_ERROR("[Installer] Failed to initialize STFS {}", pkg.filename);
        continue;
      }

      const fs::path install_path =
          is_update ? installed_update_dir
                    : (user_root / kProfileFolder / kTitleFolder /
                       kContentTypeFolder / pkg.filename);
      fs::create_directories(install_path, ec);
      if (ec) {
        REXLOG_ERROR("[Installer] Failed to create install dir {}: {}",
                     rex::path_to_utf8(install_path), ec.message());
        ec.clear();
        continue;
      }

      auto *root = device->ResolvePath("");
      if (!root) {
        REXLOG_ERROR("[Installer] Missing root entry in {}", pkg.filename);
        continue;
      }

      std::queue<rex::filesystem::Entry *> q;
      q.push(root);
      while (!q.empty() && pkg_ok) {
        if (stop_requested_.load(std::memory_order_acquire)) {
          return;
        }
        auto *entry = q.front();
        q.pop();
        for (auto &child : entry->children()) {
          q.push(child.get());
        }

        const fs::path dest_path =
            install_path /
            rex::to_path(rex::string::utf8_fix_path_separators(entry->path()));
        if (entry->attributes() & rex::filesystem::kFileAttributeDirectory) {
          fs::create_directories(dest_path, ec);
          if (ec) {
            pkg_ok = false;
            ec.clear();
          }
          continue;
        }

        fs::create_directories(dest_path.parent_path(), ec);
        ec.clear();

        rex::filesystem::File *in_file = nullptr;
        if (entry->Open(rex::filesystem::FileAccess::kFileReadData, &in_file) !=
                0 ||
            !in_file) {
          pkg_ok = false;
          break;
        }
        FILE *out_file = rex::filesystem::OpenFile(dest_path, "wb");
        if (!out_file) {
          in_file->Destroy();
          pkg_ok = false;
          break;
        }

        size_t remaining = entry->size();
        size_t offset = 0;
        const std::string entry_name = entry->name();
        while (remaining > 0) {
          if (stop_requested_.load(std::memory_order_acquire)) {
            std::fclose(out_file);
            in_file->Destroy();
            return;
          }
          const size_t to_read = std::min(remaining, kChunkSize);
          size_t bytes_read = 0;
          in_file->ReadSync(std::span<uint8_t>(copy_buf.data(), to_read),
                            offset, &bytes_read);
          if (bytes_read == 0) {
            pkg_ok = false;
            break;
          }
          if (std::fwrite(copy_buf.data(), 1, bytes_read, out_file) !=
              bytes_read) {
            pkg_ok = false;
            break;
          }
          offset += bytes_read;
          remaining -= bytes_read;

          const uint64_t done =
              bytes_done_.fetch_add(uint64_t(bytes_read),
                                    std::memory_order_relaxed) +
              uint64_t(bytes_read);
          const double done_mb = double(done) / (1024.0 * 1024.0);
          const double tot_mb =
              double(bytes_total_.load(std::memory_order_relaxed)) /
              (1024.0 * 1024.0);
          std::lock_guard lock(status_mtx_);
          status_detail_ = fmt::format("[{}/{}] {} - {} ({:.1f} / {:.1f} MB)",
                                       i + 1, queue_.size(), pkg.display_name,
                                       entry_name, done_mb, tot_mb);
        }
        if (std::fclose(out_file) != 0) {
          pkg_ok = false;
        }
        in_file->Destroy();
      }

      uint32_t license_mask = 0;
      for (size_t li = 0; li < 0x10; ++li) {
        if (device->header().header.licenses[li].license_flags) {
          license_mask |= device->header().header.licenses[li].license_bits;
        }
      }
      if (license_mask == 0) {
        license_mask = 0xFFFFFFFFu;
      }
      device.reset();

      if (pkg_ok && !is_update) {
        rex::system::xam::XCONTENT_AGGREGATE_DATA content_data{};
        content_data.device_id =
            static_cast<uint32_t>(rex::system::xam::DummyDeviceId::HDD);
        content_data.content_type =
            rex::system::XContentType::kMarketplaceContent;
        content_data.title_id = kSdTitleId;
        content_data.xuid = 0;
        content_data.set_file_name(pkg.filename);
        content_data.set_display_name(pkg.display_name_u16);
        pkg_ok =
            WriteContentHeaderFileDirect(user_root, content_data, license_mask);
      }
    } else {
      // Loose Title Update file (.xexp / .big / .bix) ->
      // user_root/update/<rel_path>
      const fs::path dest_path = installed_update_dir / pkg.rel_path;
      fs::create_directories(dest_path.parent_path(), ec);
      ec.clear();

      FILE *in_f = rex::filesystem::OpenFile(pkg.src_path, "rb");
      FILE *out_f = in_f ? rex::filesystem::OpenFile(dest_path, "wb") : nullptr;
      if (!in_f || !out_f) {
        if (in_f)
          std::fclose(in_f);
        if (out_f)
          std::fclose(out_f);
        pkg_ok = false;
      } else {
        while (true) {
          if (stop_requested_.load(std::memory_order_acquire)) {
            std::fclose(in_f);
            std::fclose(out_f);
            return;
          }
          const size_t r = std::fread(copy_buf.data(), 1, kChunkSize, in_f);
          if (r == 0) {
            break;
          }
          if (std::fwrite(copy_buf.data(), 1, r, out_f) != r) {
            pkg_ok = false;
            break;
          }
          const uint64_t done =
              bytes_done_.fetch_add(uint64_t(r), std::memory_order_relaxed) +
              uint64_t(r);
          const double done_mb = double(done) / (1024.0 * 1024.0);
          const double tot_mb =
              double(bytes_total_.load(std::memory_order_relaxed)) /
              (1024.0 * 1024.0);
          std::lock_guard lock(status_mtx_);
          status_detail_ =
              fmt::format("[{}/{}] {} ({:.1f} / {:.1f} MB)", i + 1,
                          queue_.size(), pkg.filename, done_mb, tot_mb);
        }
        if (std::ferror(in_f)) {
          pkg_ok = false;
        }
        std::fclose(in_f);
        if (std::fclose(out_f) != 0) {
          pkg_ok = false;
        }
      }
    }

    if (pkg_ok) {
      {
        std::lock_guard lock(status_mtx_);
        status_detail_ = fmt::format("[{}/{}] Cleaning up raw file: {}", i + 1,
                                     queue_.size(), pkg.filename);
      }
      fs::remove(pkg.src_path, ec);
      if (ec) {
        REXLOG_WARN(
            "[Installer] Installed {} but failed to remove raw file {}: {}",
            pkg.filename, rex::path_to_utf8(pkg.src_path), ec.message());
        ec.clear();
      } else {
        REXLOG_INFO("[Installer] Installed & deleted raw package: {} ({})",
                    pkg.filename, pkg.display_name);
      }
    } else {
      REXLOG_ERROR("[Installer] Failed to install {}; raw file preserved",
                   pkg.filename);
    }
  }

  for (const auto &dir : scanned_dirs_) {
    fs::remove(dir / "installed.txt", ec);
    ec.clear();
  }

  if (HasInstalledUpdateXexp(installed_update_dir)) {
    paths_.update_data_root = installed_update_dir;
    REXLOG_INFO("[Installer] Title Update active at {}",
                rex::path_to_utf8(paths_.update_data_root));
  }

  bytes_done_.store(bytes_total_.load(std::memory_order_relaxed),
                    std::memory_order_release);
  {
    std::lock_guard lock(status_mtx_);
    status_title_ = "Update & DLC Installation Complete!";
    status_detail_ = "All packages installed and raw files cleaned up.";
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(450));
  install_finished_.store(true, std::memory_order_release);
}

void SdStartupDialog::FinishAndResume() {
  startup_tex_.reset();
  installing_tex_.reset();
  stage_ = Stage::kDone;
  renut::gpu::OverlayDrawer::ClearLatest();
  rex::ui::SetGameInputBlocked(false);

  if (on_done_) {
    auto cb = std::move(on_done_);
    on_done_ = nullptr;
    cb(paths_);
  }
}

void SdStartupDialog::OnDraw(ImGuiIO &io) {
  if (stage_ == Stage::kStartup) {
    DrawStartup(io);
    return;
  }

  if (stage_ == Stage::kInstalling) {
    if (install_finished_.load(std::memory_order_acquire)) {
      if (installer_thread_.joinable()) {
        installer_thread_.join();
      }
      FinishAndResume();
      return;
    }
    DrawInstalling(io);
  }
}

void SdStartupDialog::DrawStartup(ImGuiIO &io) {
  const auto now = std::chrono::steady_clock::now();
  if (!startup_timer_started_) {
    startup_start_time_ = now;
    startup_timer_started_ = true;
  }
  const uint64_t elapsed_ms =
      uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                   now - startup_start_time_)
                   .count());
  if (elapsed_ms >= kStartupDurationMs) {
    if (!queue_.empty()) {
      EnterInstallingStage();
      DrawInstalling(io);
      return;
    }
    FinishAndResume();
    return;
  }

  rex::ui::ImmediateDrawer *immediate =
      immediate_drawer_ ? immediate_drawer_() : nullptr;
  if (!startup_tex_ && !startup_tex_tried_ && immediate) {
    startup_tex_tried_ = true;
    const size_t png_len =
        size_t(g_sd_startup_png_end - g_sd_startup_png_start);
    if (png_len > 0) {
      int w = 0, h = 0;
      std::vector<uint8_t> rgba =
          rex::ui::DecodeImageRGBA(g_sd_startup_png_start, png_len, w, h);
      if (!rgba.empty() && w > 0 && h > 0) {
        startup_tex_ = immediate->CreateTexture(
            uint32_t(w), uint32_t(h), rex::ui::ImmediateTextureFilter::kLinear,
            false, rgba.data());
      } else {
        REXLOG_WARN(
            "[Startup] Failed to decode embedded startup.png ({} bytes)",
            png_len);
      }
    }
  }

  const float W = io.DisplaySize.x > 0.0f ? io.DisplaySize.x : 1280.0f;
  const float H = io.DisplaySize.y > 0.0f ? io.DisplaySize.y : 720.0f;

  ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
  ImGui::SetNextWindowSize(ImVec2(W, H), ImGuiCond_Always);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
  const ImGuiWindowFlags flags =
      ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav |
      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground;
  if (ImGui::Begin("##sd_startup", nullptr, flags)) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(W, H), IM_COL32(0, 0, 0, 255));
    DrawAspectImage(dl, startup_tex_.get(), {W, H});
  }
  ImGui::End();
  ImGui::PopStyleVar(2);
}

void SdStartupDialog::DrawInstalling(ImGuiIO &io) {
  rex::ui::ImmediateDrawer *immediate =
      immediate_drawer_ ? immediate_drawer_() : nullptr;
  if (!installing_tex_ && !installing_tex_tried_ && immediate) {
    installing_tex_tried_ = true;
    const size_t jpg_len =
        size_t(g_sd_installer_jpg_end - g_sd_installer_jpg_start);
    if (jpg_len > 0) {
      int w = 0, h = 0;
      std::vector<uint8_t> rgba =
          rex::ui::DecodeImageRGBA(g_sd_installer_jpg_start, jpg_len, w, h);
      if (!rgba.empty() && w > 0 && h > 0) {
        installing_tex_ = immediate->CreateTexture(
            uint32_t(w), uint32_t(h), rex::ui::ImmediateTextureFilter::kLinear,
            false, rgba.data());
      } else {
        REXLOG_WARN(
            "[Installer] Failed to decode embedded installer.jpg ({} bytes)",
            jpg_len);
      }
    }
  }

  const float W = io.DisplaySize.x > 0.0f ? io.DisplaySize.x : 1280.0f;
  const float H = io.DisplaySize.y > 0.0f ? io.DisplaySize.y : 720.0f;
  const float scale = H / 720.0f;

  ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
  ImGui::SetNextWindowSize(ImVec2(W, H), ImGuiCond_Always);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
  const ImGuiWindowFlags flags =
      ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav |
      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground;
  if (ImGui::Begin("##sd_installing", nullptr, flags)) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(W, H),
                      IM_COL32(8, 8, 12, 255));
    DrawAspectImage(dl, installing_tex_.get(), {W, H});

    const float panel_x0 = W * 0.05f;
    const float panel_x1 = W * 0.95f;
    const float panel_y0 = H * 0.72f;
    const float panel_y1 = H * 0.955f;
    const float pad_x = 24.0f * scale;
    const float pad_y = 14.0f * scale;

    dl->AddRectFilled(ImVec2(panel_x0, panel_y0), ImVec2(panel_x1, panel_y1),
                      IM_COL32(10, 10, 14, 222), 12.0f * scale);
    dl->AddRect(ImVec2(panel_x0, panel_y0), ImVec2(panel_x1, panel_y1),
                IM_COL32(205, 42, 42, 230), 12.0f * scale, 0, 2.0f * scale);

    std::string title, detail;
    {
      std::lock_guard lock(status_mtx_);
      title = status_title_;
      detail = status_detail_;
    }
    const uint64_t done = bytes_done_.load(std::memory_order_relaxed);
    const uint64_t total =
        std::max<uint64_t>(bytes_total_.load(std::memory_order_relaxed), 1);
    const float frac =
        std::clamp(float(double(done) / double(total)), 0.0f, 1.0f);
    const float pct = frac * 100.0f;

    ImFont *font = ImGui::GetFont();
    const float title_sz = 24.0f * scale;
    const float pct_sz = 26.0f * scale;
    const float detail_sz = 18.0f * scale;
    const float hint_sz = 16.0f * scale;

    char pct_buf[24];
    std::snprintf(pct_buf, sizeof(pct_buf), "%.1f%%", pct);

    const float text_x = panel_x0 + pad_x;
    const float right_x = panel_x1 - pad_x;
    const float top_y = panel_y0 + pad_y;

    dl->AddText(font, title_sz, ImVec2(text_x, top_y),
                IM_COL32(245, 240, 235, 255), title.c_str());
    const ImVec2 pct_size = font->CalcTextSizeA(pct_sz, FLT_MAX, 0.0f, pct_buf);
    dl->AddText(font, pct_sz,
                ImVec2(right_x - pct_size.x, top_y - 1.0f * scale),
                IM_COL32(255, 196, 64, 255), pct_buf);

    const float bar_y0 = top_y + title_sz + 10.0f * scale;
    const float bar_h = 22.0f * scale;
    const float bar_y1 = bar_y0 + bar_h;
    dl->AddRectFilled(ImVec2(text_x, bar_y0), ImVec2(right_x, bar_y1),
                      IM_COL32(36, 34, 42, 245), 6.0f * scale);
    if (frac > 0.001f) {
      const float fill_x1 = text_x + (right_x - text_x) * frac;
      dl->AddRectFilledMultiColor(
          ImVec2(text_x, bar_y0), ImVec2(fill_x1, bar_y1),
          IM_COL32(185, 32, 32, 255), IM_COL32(245, 180, 48, 255),
          IM_COL32(245, 180, 48, 255), IM_COL32(185, 32, 32, 255));
    }
    dl->AddRect(ImVec2(text_x, bar_y0), ImVec2(right_x, bar_y1),
                IM_COL32(220, 75, 55, 180), 6.0f * scale, 0, 1.5f * scale);

    const float detail_y = bar_y1 + 10.0f * scale;
    dl->AddText(font, detail_sz, ImVec2(text_x, detail_y),
                IM_COL32(222, 226, 234, 255), detail.c_str(), nullptr,
                right_x - text_x);

    const char *hint =
        "Tip: Press + and - together anytime to open the Settings Menu";
    const float hint_y = panel_y1 - pad_y - hint_sz + 2.0f * scale;
    dl->AddText(font, hint_sz, ImVec2(text_x, hint_y),
                IM_COL32(235, 195, 130, 220), hint);
  }
  ImGui::End();
  ImGui::PopStyleVar(2);
}

} // namespace sd
