/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * Minimal vendor.xiaomi.hardware.misys.common.IMiSysImpl (AIDL, version 2) for
 * Camera 6.8 on amethyst.
 *
 * HyperOS hosts this interface in /vendor/bin/hypsys_vendor. The camera app uses it
 * to write the files it shares with the camera HAL: watermark images and fonts under
 * /data/vendor/camera/ and /mnt/vendor/persist/camera/, which the app's own uid
 * cannot write. Without it the app's watermark sync fails and watermarks are lost.
 *
 * This implementation serves only file operations, and only below those two
 * directories. The virtual camera calls answer "unsupported" and MiSysSetProp is
 * refused. Transaction codes and parcel layouts follow the AIDL v2 stub the app
 * bundles (interface hash f94424d9bfcde823607b98c3ca4ba467690acb7f). The class is
 * written against libbinder_ndk directly, so no Xiaomi AIDL files are needed.
 *
 * A failed operation returns STATUS_UNKNOWN_ERROR from onTransact, which the Java
 * proxy raises as RemoteException; every call site in the app catches it.
 */

#define LOG_TAG "amethyst-misys"

#include <dirent.h>
#include <fcntl.h>
#include <grp.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <unistd.h>

#include <cerrno>
#include <climits>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/strings.h>
#include <android-base/unique_fd.h>
#include <android/binder_ibinder.h>
#include <android/binder_manager.h>
#include <android/binder_parcel.h>
#include <android/binder_process.h>
#include <android/binder_stability.h>
#include <android/binder_status.h>

using android::base::unique_fd;

namespace {

constexpr char kDescriptor[] = "vendor.xiaomi.hardware.misys.common.IMiSysImpl";
constexpr char kInstance[] = "vendor.xiaomi.hardware.misys.common.IMiSysImpl/default";
constexpr int32_t kVersion = 2;
constexpr char kHash[] = "f94424d9bfcde823607b98c3ca4ba467690acb7f";

// The only trees the service touches.
constexpr const char* kRoots[] = {"/data/vendor/camera", "/mnt/vendor/persist/camera"};

// Largest file returned through a binder reply (MiSysReadBuffer, MiSysReadFile).
// Bigger files go through ReadFromFile's shared memory.
constexpr off_t kMaxReplyBytes = 512 * 1024;

enum Tx : transaction_code_t {
    DirListFiles = FIRST_CALL_TRANSACTION + 0,
    EraseFileOrDirectory,
    MiSysReadFile,
    MiSysWriteFile,
    IsExists,
    MiSysCreateFolder,
    MiSysReadBuffer,
    MiSysWriteBuffer,
    SetVirtualCameraConfig,
    ConnectVirtualCamera,
    DisconnectVirtualCamera,
    OnFrameData,
    RegisterVCameraCallback,
    UnregisterVCameraCallback,
    GetFileSize,
    MiSysSetProp,
    ReadFromFile,
    WriteToFile,
    GetPartitionSize,
    MiSysCreateFolderMode,
    CopyFile,
    DirIntgrFiles,
    GetInterfaceHash = FIRST_CALL_TRANSACTION + 16777213,
    GetInterfaceVersion = FIRST_CALL_TRANSACTION + 16777214,
};

// ---------------------------------------------------------------------------------
// Parcel helpers

bool StringAllocator(void* data, int32_t length, char** buffer) {
    auto* out = static_cast<std::optional<std::string>*>(data);
    if (length < 0) {
        out->reset();
        *buffer = nullptr;
        return true;
    }
    out->emplace(length, '\0');
    *buffer = (*out)->data();
    return true;
}

bool ReadString(const AParcel* in, std::string* out) {
    std::optional<std::string> value;
    if (AParcel_readString(in, &value, StringAllocator) != STATUS_OK) return false;
    // The allocator reserves room for the terminating NUL.
    *out = value ? std::string(value->c_str()) : std::string();
    return true;
}

bool ByteAllocator(void* data, int32_t length, int8_t** buffer) {
    auto* out = static_cast<std::optional<std::vector<int8_t>>*>(data);
    if (length < 0) {
        out->reset();
        *buffer = nullptr;
        return true;
    }
    out->emplace(length);
    *buffer = (*out)->data();
    return true;
}

bool ReadBytes(const AParcel* in, std::vector<int8_t>* out) {
    std::optional<std::vector<int8_t>> value;
    if (AParcel_readByteArray(in, &value, ByteAllocator) != STATUS_OK) return false;
    *out = value ? std::move(*value) : std::vector<int8_t>();
    return true;
}

binder_status_t WriteOk(AParcel* out) {
    AStatus* ok = AStatus_newOk();
    binder_status_t status = AParcel_writeStatusHeader(out, ok);
    AStatus_delete(ok);
    return status;
}

struct FileInfo {
    std::string name;
    int64_t size;
    int64_t mtime;
};

// writeTypedArray of the structured parcelable FileInfo {String name; long fileSize; long mtime;}.
binder_status_t WriteFileInfos(AParcel* out, const std::vector<FileInfo>& infos) {
    binder_status_t s = AParcel_writeInt32(out, static_cast<int32_t>(infos.size()));
    for (const FileInfo& info : infos) {
        if (s == STATUS_OK) s = AParcel_writeInt32(out, 1);  // non-null element
        int32_t start = AParcel_getDataPosition(out);
        if (s == STATUS_OK) s = AParcel_writeInt32(out, 0);  // size, patched below
        if (s == STATUS_OK) s = AParcel_writeString(out, info.name.c_str(), info.name.size());
        if (s == STATUS_OK) s = AParcel_writeInt64(out, info.size);
        if (s == STATUS_OK) s = AParcel_writeInt64(out, info.mtime);
        if (s != STATUS_OK) return s;
        int32_t end = AParcel_getDataPosition(out);
        AParcel_setDataPosition(out, start);
        AParcel_writeInt32(out, end - start);
        AParcel_setDataPosition(out, end);
    }
    return s;
}

// readTypedObject of the structured parcelable Ashmem {ParcelFileDescriptor fd; long size;}.
bool ReadAshmem(const AParcel* in, unique_fd* fd, int64_t* size) {
    int32_t present = 0;
    if (AParcel_readInt32(in, &present) != STATUS_OK || present == 0) return false;
    int32_t start = AParcel_getDataPosition(in);
    int32_t parcelableSize = 0;
    if (AParcel_readInt32(in, &parcelableSize) != STATUS_OK || parcelableSize < 4) return false;
    int raw = -1;
    if (AParcel_readParcelFileDescriptor(in, &raw) != STATUS_OK) return false;
    fd->reset(raw);
    if (AParcel_readInt64(in, size) != STATUS_OK) return false;
    AParcel_setDataPosition(in, start + parcelableSize);
    return fd->get() >= 0 && *size >= 0;
}

// ---------------------------------------------------------------------------------
// Paths

bool HasDotDot(const std::string& path) {
    for (const std::string& part : android::base::Split(path, "/")) {
        if (part == "..") return true;
    }
    return false;
}

std::string Collapse(const std::string& path) {
    std::string out;
    for (char c : path) {
        if (c == '/' && !out.empty() && out.back() == '/') continue;
        out += c;
    }
    while (out.size() > 1 && out.back() == '/') out.pop_back();
    return out;
}

const char* RootOf(const std::string& path) {
    for (const char* root : kRoots) {
        size_t n = strlen(root);
        if (path.compare(0, n, root) == 0 && (path.size() == n || path[n] == '/')) return root;
    }
    return nullptr;
}

// dir + name below one of kRoots, with no ".." and no symlink leading out of the root.
bool Resolve(const std::string& dir, const std::string& name, std::string* out) {
    if (dir.empty() || dir[0] != '/' || HasDotDot(dir) || HasDotDot(name)) return false;
    std::string path = Collapse(name.empty() ? dir : dir + "/" + name);
    const char* root = RootOf(path);
    if (root == nullptr) return false;
    // The deepest existing ancestor must still resolve inside the same root.
    std::string probe = path;
    char real[PATH_MAX];
    while (realpath(probe.c_str(), real) == nullptr) {
        size_t slash = probe.rfind('/');
        if (slash == std::string::npos || slash == 0) return false;
        probe.resize(slash);
    }
    if (RootOf(real) != root && strcmp(real, root) != 0) {
        LOG(WARNING) << "refusing " << path << ": resolves to " << real;
        return false;
    }
    *out = path;
    return true;
}

bool IsRoot(const std::string& path) {
    for (const char* root : kRoots) {
        if (path == root) return true;
    }
    return false;
}

// Files are read by the camera HAL (cameraserver, in the camera group).
// Vendor code can't include <private/android_filesystem_config.h>, so look the
// group up by name (bionic resolves Android's fixed ids, "camera" is AID_CAMERA).
gid_t CameraGid() {
    static const gid_t gid = [] {
        const struct group* gr = getgrnam("camera");
        if (gr == nullptr) {
            LOG(ERROR) << "no camera group; files keep the service's group";
            return static_cast<gid_t>(-1);
        }
        return gr->gr_gid;
    }();
    return gid;
}

void ShareWithCamera(int fd, mode_t mode) {
    fchown(fd, -1, CameraGid());
    fchmod(fd, mode);
}

bool MakeDirs(const std::string& path, mode_t mode) {
    if (path.empty()) return false;
    struct stat st;
    if (stat(path.c_str(), &st) == 0) return S_ISDIR(st.st_mode);
    size_t slash = path.rfind('/');
    if (slash != std::string::npos && slash > 0 && !MakeDirs(path.substr(0, slash), mode)) return false;
    if (mkdir(path.c_str(), mode) != 0 && errno != EEXIST) {
        PLOG(ERROR) << "mkdir " << path;
        return false;
    }
    unique_fd dirfd(open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (dirfd >= 0) ShareWithCamera(dirfd.get(), mode);
    return true;
}

bool Parent(const std::string& path, std::string* parent) {
    size_t slash = path.rfind('/');
    if (slash == std::string::npos || slash == 0) return false;
    *parent = path.substr(0, slash);
    return true;
}

// Writes through a temporary file and renames it over the target, so the HAL never
// sees a half-written watermark.
bool WriteAtomically(const std::string& path, const void* data, size_t length, bool append) {
    std::string parent;
    if (!Parent(path, &parent) || !MakeDirs(parent, 0775)) return false;
    if (append) {
        unique_fd fd(open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NOFOLLOW, 0664));
        if (fd < 0) return false;
        ShareWithCamera(fd.get(), 0664);
        return android::base::WriteFully(fd.get(), data, length);
    }
    std::string tmp = path + ".misys-tmp";
    unique_fd fd(open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0664));
    if (fd < 0) {
        PLOG(ERROR) << "open " << tmp;
        return false;
    }
    ShareWithCamera(fd.get(), 0664);
    bool ok = android::base::WriteFully(fd.get(), data, length) && fsync(fd.get()) == 0;
    fd.reset();
    if (!ok || rename(tmp.c_str(), path.c_str()) != 0) {
        PLOG(ERROR) << "write " << path;
        unlink(tmp.c_str());
        return false;
    }
    return true;
}

bool ReadSmallFile(const std::string& path, std::string* out) {
    unique_fd fd(open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW));
    struct stat st;
    if (fd < 0 || fstat(fd.get(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > kMaxReplyBytes) {
        return false;
    }
    return android::base::ReadFdToString(fd.get(), out);
}

bool RemoveTree(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return errno == ENOENT;
    if (!S_ISDIR(st.st_mode)) return unlink(path.c_str()) == 0;
    std::unique_ptr<DIR, int (*)(DIR*)> dir(opendir(path.c_str()), closedir);
    if (!dir) return false;
    bool ok = true;
    while (dirent* e = readdir(dir.get())) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        ok &= RemoveTree(path + "/" + e->d_name);
    }
    return ok && rmdir(path.c_str()) == 0;
}

void ListFiles(const std::string& path, const std::string& prefix, bool recursive,
               std::vector<FileInfo>* out) {
    std::unique_ptr<DIR, int (*)(DIR*)> dir(opendir(path.c_str()), closedir);
    if (!dir) return;
    while (dirent* e = readdir(dir.get())) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        std::string child = path + "/" + e->d_name;
        struct stat st;
        if (lstat(child.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (recursive) ListFiles(child, prefix + e->d_name + "/", true, out);
            else out->push_back({e->d_name, 0, static_cast<int64_t>(st.st_mtime)});
        } else if (S_ISREG(st.st_mode)) {
            out->push_back({prefix + e->d_name, static_cast<int64_t>(st.st_size),
                            static_cast<int64_t>(st.st_mtime)});
        }
    }
}

// ---------------------------------------------------------------------------------
// Transactions

binder_status_t OnTransact(AIBinder*, transaction_code_t code, const AParcel* in, AParcel* out) {
    constexpr binder_status_t kFail = STATUS_UNKNOWN_ERROR;
    std::string a, b, c, path;

    switch (code) {
        case GetInterfaceVersion:
            if (WriteOk(out) != STATUS_OK) return kFail;
            return AParcel_writeInt32(out, kVersion);

        case GetInterfaceHash:
            if (WriteOk(out) != STATUS_OK) return kFail;
            return AParcel_writeString(out, kHash, strlen(kHash));

        case DirListFiles:
        case DirIntgrFiles: {
            if (!ReadString(in, &a) || !Resolve(a, "", &path)) return kFail;
            std::vector<FileInfo> infos;
            ListFiles(path, "", code == DirIntgrFiles, &infos);
            if (WriteOk(out) != STATUS_OK) return kFail;
            return WriteFileInfos(out, infos);
        }

        case EraseFileOrDirectory:
            if (!ReadString(in, &a) || !ReadString(in, &b) || !Resolve(a, b, &path)) return kFail;
            if (IsRoot(path)) {
                LOG(WARNING) << "refusing to erase " << path;
                return kFail;
            }
            if (!RemoveTree(path)) {
                PLOG(ERROR) << "erase " << path;
                return kFail;
            }
            return WriteOk(out);

        case MiSysReadFile: {
            std::string data;
            if (!ReadString(in, &a) || !ReadString(in, &b) || !Resolve(a, b, &path) ||
                !ReadSmallFile(path, &data)) {
                return kFail;
            }
            if (WriteOk(out) != STATUS_OK) return kFail;
            return AParcel_writeString(out, data.c_str(), data.size());
        }

        case MiSysWriteFile: {
            int32_t length = 0;
            int8_t append = 0;
            if (!ReadString(in, &a) || !ReadString(in, &b) || !ReadString(in, &c) ||
                AParcel_readInt32(in, &length) != STATUS_OK || AParcel_readByte(in, &append) != STATUS_OK ||
                !Resolve(a, b, &path)) {
                return kFail;
            }
            size_t n = (length >= 0 && static_cast<size_t>(length) < c.size()) ? length : c.size();
            if (!WriteAtomically(path, c.data(), n, append != 0)) return kFail;
            return WriteOk(out);
        }

        case IsExists: {
            if (!ReadString(in, &a) || !ReadString(in, &b)) return kFail;
            struct stat st;
            bool exists = Resolve(a, b, &path) && stat(path.c_str(), &st) == 0;
            if (WriteOk(out) != STATUS_OK) return kFail;
            return AParcel_writeBool(out, exists);
        }

        case MiSysCreateFolder:
        case MiSysCreateFolderMode: {
            int32_t mode = 0775;
            if (!ReadString(in, &a) || !ReadString(in, &b)) return kFail;
            if (code == MiSysCreateFolderMode && AParcel_readInt32(in, &mode) != STATUS_OK) return kFail;
            if (!Resolve(a, b, &path) || !MakeDirs(path, (mode & 0777) | 0700)) return kFail;
            return WriteOk(out);
        }

        case MiSysReadBuffer: {
            std::string data;
            if (!ReadString(in, &a) || !ReadString(in, &b) || !Resolve(a, b, &path) ||
                !ReadSmallFile(path, &data)) {
                return kFail;
            }
            if (WriteOk(out) != STATUS_OK) return kFail;
            return AParcel_writeByteArray(out, reinterpret_cast<const int8_t*>(data.data()), data.size());
        }

        case MiSysWriteBuffer: {
            std::vector<int8_t> data;
            int64_t length = 0;
            if (!ReadString(in, &a) || !ReadString(in, &b) || !ReadBytes(in, &data) ||
                AParcel_readInt64(in, &length) != STATUS_OK || !Resolve(a, b, &path)) {
                return kFail;
            }
            size_t n = (length >= 0 && static_cast<uint64_t>(length) < data.size()) ? length : data.size();
            if (!WriteAtomically(path, data.data(), n, false)) return kFail;
            return WriteOk(out);
        }

        case GetFileSize: {
            struct stat st;
            if (!ReadString(in, &a) || !ReadString(in, &b) || !Resolve(a, b, &path) ||
                stat(path.c_str(), &st) != 0) {
                return kFail;
            }
            if (WriteOk(out) != STATUS_OK) return kFail;
            return AParcel_writeInt64(out, st.st_size);
        }

        case GetPartitionSize: {
            struct statvfs vfs;
            if (!ReadString(in, &a) || !ReadString(in, &b) || !Resolve(a, b, &path) ||
                statvfs(path.c_str(), &vfs) != 0) {
                return kFail;
            }
            if (WriteOk(out) != STATUS_OK) return kFail;
            return AParcel_writeInt64(out, static_cast<int64_t>(vfs.f_bavail) * vfs.f_frsize);
        }

        case ReadFromFile: {
            unique_fd mem;
            int64_t memSize = 0;
            if (!ReadAshmem(in, &mem, &memSize) || !ReadString(in, &a) || !ReadString(in, &b) ||
                !Resolve(a, b, &path)) {
                return kFail;
            }
            unique_fd fd(open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW));
            struct stat st;
            if (fd < 0 || fstat(fd.get(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > memSize) {
                return kFail;
            }
            if (st.st_size > 0) {
                void* map = mmap(nullptr, st.st_size, PROT_WRITE, MAP_SHARED, mem.get(), 0);
                if (map == MAP_FAILED) return kFail;
                bool ok = android::base::ReadFully(fd.get(), map, st.st_size);
                munmap(map, st.st_size);
                if (!ok) return kFail;
            }
            return WriteOk(out);
        }

        case WriteToFile: {
            unique_fd mem;
            int64_t memSize = 0, length = 0;
            if (!ReadAshmem(in, &mem, &memSize) || !ReadString(in, &a) || !ReadString(in, &b) ||
                AParcel_readInt64(in, &length) != STATUS_OK || length < 0 || length > memSize ||
                !Resolve(a, b, &path)) {
                return kFail;
            }
            void* map = nullptr;
            if (length > 0) {
                map = mmap(nullptr, length, PROT_READ, MAP_SHARED, mem.get(), 0);
                if (map == MAP_FAILED) return kFail;
            }
            bool ok = WriteAtomically(path, map, length, false);
            if (map != nullptr) munmap(map, length);
            if (!ok) return kFail;
            return WriteOk(out);
        }

        case CopyFile: {
            std::string from, data;
            if (!ReadString(in, &a) || !ReadString(in, &b) || !Resolve(a, "", &from) ||
                !Resolve(b, "", &path)) {
                return kFail;
            }
            if (!android::base::ReadFileToString(from, &data) ||
                !WriteAtomically(path, data.data(), data.size(), false)) {
                return kFail;
            }
            return WriteOk(out);
        }

        case MiSysSetProp:
            if (ReadString(in, &a)) LOG(WARNING) << "MiSysSetProp(" << a << ") refused";
            return kFail;

        // No virtual camera on amethyst.
        case SetVirtualCameraConfig:
        case ConnectVirtualCamera:
        case DisconnectVirtualCamera:
        case OnFrameData:
            if (WriteOk(out) != STATUS_OK) return kFail;
            return AParcel_writeBool(out, false);

        case RegisterVCameraCallback:
        case UnregisterVCameraCallback:
            return WriteOk(out);

        default:
            return STATUS_UNKNOWN_TRANSACTION;
    }
}

void* OnCreate(void* args) {
    return args;
}

void OnDestroy(void*) {}

}  // namespace

int main() {
    android::base::InitLogging(nullptr, android::base::LogdLogger(android::base::SYSTEM));
    umask(0002);

    AIBinder_Class* clazz = AIBinder_Class_define(kDescriptor, OnCreate, OnDestroy, OnTransact);
    AIBinder* binder = AIBinder_new(clazz, nullptr);
    // The camera app (system partition) calls this vendor service.
    AIBinder_markVintfStability(binder);

    binder_status_t status = AServiceManager_addService(binder, kInstance);
    CHECK_EQ(status, STATUS_OK) << "failed to register " << kInstance;

    ABinderProcess_setThreadPoolMaxThreadCount(1);
    ABinderProcess_startThreadPool();
    ABinderProcess_joinThreadPool();
    return EXIT_FAILURE;  // not reached
}
