// SPDX-License-Identifier: GPL-2.0-or-later
#include "PS4NTFS.h"
#include "PS4USBCheck.h"
#include "FileItem.h"
#include "FileItemList.h"
#include "URL.h"
#include "filesystem/IDirectory.h"
#include "filesystem/IFile.h"
#include "utils/log.h"

#include <ntfs-reader.h>
#include <algorithm>
#include <memory>
#include <mutex>
#include <vector>

namespace XFILE
{
namespace
{
constexpr char ROOT[] = "ntfs://usb/";

// NTFS-3G has process-wide locale and cache state. Keep Kodi callbacks out
// of this critical section and never retain a mount after the last operation.
std::mutex& Lock()
{
  static std::mutex guard;
  return guard;
}

struct Path
{
  std::string name;
  std::string relative;
  std::string prefix{ROOT};

  bool Parse(const CURL& url)
  {
    if (url.GetHostName() != "usb" || !url.GetUserName().empty() || url.GetPort() != 0)
      return false;
    const auto& file = url.GetFileName();
    if (file.empty())
      return true;
    if (file.size() > 12288)
      return false;
    auto end = file.find('/');
    name = file.substr(0, end);
    if (!KODI::PLATFORM::PS4::USB::PartitionName(name.c_str()))
      return false;
    prefix += name + "/";
    while (end != std::string::npos && end + 1 < file.size())
    {
      const auto begin = end + 1;
      end = file.find('/', begin);
      auto component = CURL::Decode(file.substr(begin, end - begin));
      if (component.empty() || component == "." || component == ".." ||
          component.find_first_of("/\\:") != std::string::npos ||
          component.find('\0') != std::string::npos || component.size() > 1020)
        return false;
      if (!relative.empty())
        relative += '/';
      relative += component;
      prefix += CURL::Encode(component) + "/";
    }
    return relative.size() <= 4096;
  }
};

class Reader
{
public:
  Reader() = default;
  Reader(const Reader&) = delete;
  Reader& operator=(const Reader&) = delete;
  ~Reader() { Reset(); }
  void Reset()
  {
    if (fs)
    {
      std::lock_guard guard(Lock());
      ps4_ntfs_close(fs);
      fs = nullptr;
    }
    if (fd >= 0)
      sceKernelClose(fd);
    fd = -1;
  }
  bool Device(const std::string& name)
  {
    Reset();
    if (!KODI::PLATFORM::PS4::USB::PartitionName(name.c_str()))
      return false;
    const std::string path = "/dev/" + name;
    struct stat st{};
    if (lstat(path.c_str(), &st) == 0 && !S_ISCHR(st.st_mode) && !S_ISBLK(st.st_mode))
      return false;
    fd = sceKernelOpen(path.c_str(), O_RDONLY, 0);
    return fd >= 0;
  }
  bool Open(const Path& path, bool dir)
  {
    if (!Device(path.name))
      return false;
    int error;
    {
      std::lock_guard guard(Lock());
      fs = ps4_ntfs_open(fd, path.relative.c_str(), dir);
      error = errno;
    }
    if (!fs)
    {
      Reset();
      if (error != ENOENT)
        CLog::Log(LOGWARNING, "PS4 NTFS {} open failed errno={}", path.name, error);
    }
    return fs != nullptr;
  }
  int fd{-1};
  ps4_ntfs* fs{nullptr};
};

struct Entry
{
  std::string label;
  bool folder;
};
struct Listing
{
  std::vector<Entry> rows;
  bool failed{false};
};

int Append(void* opaque, const char* label, int directory)
{
  auto& listing = *static_cast<Listing*>(opaque);
  if (listing.rows.size() >= 50000)
  {
    listing.failed = true;
    return -1;
  }
  try
  {
    listing.rows.push_back({label, directory != 0});
    return 0;
  }
  catch (...)
  {
    listing.failed = true;
    return -1;
  }
}

class NTFSDirectory final : public IDirectory
{
public:
  CacheType GetCacheType(const CURL&) const override { return CacheType::NEVER; }

  bool Exists(const CURL& url) override
  {
    Path path;
    Reader reader;
    return path.Parse(url) && (path.name.empty() || reader.Open(path, true));
  }

  bool GetDirectory(const CURL& url, CFileItemList& items) override
  {
    Path path;
    if (!path.Parse(url))
      return false;
    Listing listing;
    if (path.name.empty())
    {
      DIR* dir = opendir("/dev");
      if (!dir)
        return false;
      alignas(4096) uint8_t block[4096];
      while (const auto* ent = readdir(dir))
      {
        if (!KODI::PLATFORM::PS4::USB::PartitionName(ent->d_name))
          continue;
        Reader probe;
        if (!probe.Device(ent->d_name))
          continue;
        const size_t size = sceKernelRead(probe.fd, block, sizeof(block));
        if (size <= sizeof(block) &&
            !std::strcmp(KODI::PLATFORM::PS4::USB::Signature(block, size), "NTFS"))
          listing.rows.push_back({ent->d_name, true});
      }
      closedir(dir);
      CLog::Log(LOGINFO, "PS4 NTFS visible partitions={}", listing.rows.size());
    }
    else
    {
      Reader reader;
      if (!reader.Open(path, true))
        return false;
      int rc;
      {
        std::lock_guard guard(Lock());
        rc = ps4_ntfs_list(reader.fs, Append, &listing);
      }
      CLog::Log(LOGINFO, "PS4 NTFS {} list result={} entries={}", path.name, rc, listing.rows.size());
      if (rc < 0 || listing.failed)
        return false;
    }
    for (const auto& entry : listing.rows)
    {
      auto target = path.prefix + CURL::Encode(entry.label);
      if (entry.folder)
        target += '/';
      auto item = std::make_shared<CFileItem>(target, entry.folder);
      item->SetLabel(entry.label);
      items.Add(item);
    }
    return true;
  }
};

class NTFSFile final : public IFile
{
  Reader m_reader;
  int64_t m_pos{0};
public:
  bool Open(const CURL& url) override
  {
    Close();
    Path path;
    return path.Parse(url) && !path.relative.empty() && m_reader.Open(path, false);
  }
  bool Exists(const CURL& url) override
  {
    NTFSFile file;
    return file.Open(url);
  }
  int Stat(const CURL& url, struct __stat64* info) override
  {
    NTFSFile file;
    if (!file.Open(url))
      return -1;
    return file.Stat(info);
  }
  int Stat(struct __stat64* info) override
  {
    if (!m_reader.fs || !info)
      return -1;
    *info = {};
    info->st_mode = S_IFREG | 0444;
    info->st_size = GetLength();
    return 0;
  }
  int64_t GetPosition() override { return m_reader.fs ? m_pos : -1; }
  int64_t GetLength() override { return m_reader.fs ? ps4_ntfs_size(m_reader.fs) : -1; }
  void Close() override
  {
    m_reader.Reset();
    m_pos = 0;
  }
  int64_t Seek(int64_t delta, int whence) override
  {
    if (!m_reader.fs || (whence != SEEK_SET && whence != SEEK_CUR && whence != SEEK_END))
      return -1;
    const int64_t base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? m_pos : GetLength();
    int64_t pos;
    if (__builtin_add_overflow(base, delta, &pos) || pos < 0)
      return -1;
    return m_pos = pos;
  }
  ssize_t Read(void* dst, size_t count) override
  {
    if (!m_reader.fs || (!dst && count))
      return -1;
    std::lock_guard guard(Lock());
    const auto got = ps4_ntfs_read(m_reader.fs, m_pos, dst, std::min<size_t>(count, 1024 * 1024));
    if (got > 0)
      m_pos += got;
    return got;
  }
};
} // namespace
IDirectory* CreatePS4NTFSDirectory() { return new NTFSDirectory; }
IFile* CreatePS4NTFSFile() { return new NTFSFile; }
} // namespace XFILE
