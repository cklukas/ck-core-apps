// Copyright (c) 2026 C. Klukas. All rights reserved.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "posix_todo_repository.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <pwd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

namespace ck::todo {
namespace {

std::atomic<std::uint64_t> g_tmp_counter{1};

template <class T>
RepositoryResult<T> failure(RepositoryErrorCode code, std::string diagnostic) {
    return RepositoryResult<T>::failure(code, std::move(diagnostic));
}

std::string decimal(std::uint64_t value) {
    std::array<char, 24> buffer{};
    const auto converted = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
    return std::string(buffer.data(), static_cast<std::size_t>(converted.ptr - buffer.data()));
}

std::string hex64(std::uint64_t value) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string out(16, '0');
    for (int i = 15; i >= 0; --i) {
        out[static_cast<std::size_t>(i)] = digits[value & 0xFU];
        value >>= 4U;
    }
    return out;
}

std::string strip_trailing_slashes(std::string path) {
    while (path.size() > 1 && path.back() == '/') {
        path.pop_back();
    }
    return path;
}

std::string join_path(const std::string& dir, const std::string& child) {
    if (dir.empty()) return child;
    if (dir.back() == '/') return dir + child;
    return dir + "/" + child;
}

std::string parent_dir(const std::string& path) {
    const std::size_t slash = path.find_last_of('/');
    if (slash == std::string::npos) return ".";
    if (slash == 0) return "/";
    return path.substr(0, slash);
}

std::string base_name(const std::string& path) {
    const std::size_t slash = path.find_last_of('/');
    if (slash == std::string::npos) return path;
    return path.substr(slash + 1);
}

bool mkdir_p(const std::string& path) {
    if (path.empty()) return false;
    std::string current;
    std::size_t pos = 0;
    if (path[0] == '/') {
        current = "/";
        pos = 1;
    }
    while (pos <= path.size()) {
        const std::size_t next = path.find('/', pos);
        const std::string segment = (next == std::string::npos)
                                        ? path.substr(pos)
                                        : path.substr(pos, next - pos);
        if (!segment.empty()) {
            if (!current.empty() && current.back() != '/') current.push_back('/');
            current += segment;
            if (::mkdir(current.c_str(), 0755) != 0 && errno != EEXIST) {
                return false;
            }
        }
        if (next == std::string::npos) break;
        pos = next + 1;
    }
    struct stat st{};
    return ::stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

void fsync_directory(const std::string& dir_path) {
    const int fd = ::open(dir_path.c_str(), O_RDONLY | O_DIRECTORY);
    if (fd >= 0) {
        (void)::fsync(fd);
        ::close(fd);
    }
}

bool write_all(int fd, const std::string& data) {
    const char* ptr = data.data();
    std::size_t remaining = data.size();
    while (remaining > 0) {
        const ssize_t n = ::write(fd, ptr, remaining);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        ptr += static_cast<std::size_t>(n);
        remaining -= static_cast<std::size_t>(n);
    }
    return true;
}

struct ReadFileResult {
    std::string contents;
    struct stat st{};
};

std::optional<ReadFileResult> read_regular_file(const std::string& path, bool& missing) {
    missing = false;
    const int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) {
        if (errno == ENOENT) missing = true;
        return std::nullopt;
    }
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        ::close(fd);
        return std::nullopt;
    }
    if (static_cast<std::uint64_t>(st.st_size) > TodoCodecLimits::max_input_bytes) {
        ::close(fd);
        return std::nullopt;
    }
    std::string contents;
    contents.reserve(static_cast<std::size_t>(st.st_size));
    std::array<char, 8192> buf{};
    for (;;) {
        const ssize_t n = ::read(fd, buf.data(), buf.size());
        if (n < 0) {
            if (errno == EINTR) continue;
            ::close(fd);
            return std::nullopt;
        }
        if (n == 0) break;
        if (contents.size() + static_cast<std::size_t>(n) > TodoCodecLimits::max_input_bytes) {
            ::close(fd);
            return std::nullopt;
        }
        contents.append(buf.data(), static_cast<std::size_t>(n));
    }
    ::close(fd);
    return ReadFileResult{std::move(contents), st};
}

// Dual 64-bit content hash (FNV-1a + DJB2-xor) combined with stat metadata so
// external changes are always detected even within the same filesystem tick.
std::string content_fingerprint(const std::string& data, const struct stat& st) {
    std::uint64_t h1 = 14695981039346656037ULL;
    std::uint64_t h2 = 5381ULL;
    for (const unsigned char c : data) {
        h1 ^= static_cast<std::uint64_t>(c);
        h1 *= 1099511628211ULL;
        h2 = ((h2 << 5U) + h2) ^ static_cast<std::uint64_t>(c);
    }
#if defined(__APPLE__)
    const std::uint64_t mtime_sec = static_cast<std::uint64_t>(st.st_mtimespec.tv_sec);
    const std::uint64_t mtime_nsec = static_cast<std::uint64_t>(st.st_mtimespec.tv_nsec);
#else
    const std::uint64_t mtime_sec = static_cast<std::uint64_t>(st.st_mtim.tv_sec);
    const std::uint64_t mtime_nsec = static_cast<std::uint64_t>(st.st_mtim.tv_nsec);
#endif
    return "file:" + decimal(static_cast<std::uint64_t>(st.st_dev)) + ":" +
           decimal(static_cast<std::uint64_t>(st.st_ino)) + ":" +
           decimal(static_cast<std::uint64_t>(st.st_size)) + ":" +
           decimal(mtime_sec) + "." + decimal(mtime_nsec) + ":" +
           hex64(h1) + hex64(h2);
}

enum class WriteStatus { Ok, Conflict, IoError };

std::string make_temp_path(const std::string& target_path) {
    const std::uint64_t seq = g_tmp_counter.fetch_add(1, std::memory_order_relaxed);
    return join_path(parent_dir(target_path),
                     "." + base_name(target_path) + ".tmp." +
                         decimal(static_cast<std::uint64_t>(::getpid())) + "." + decimal(seq));
}

WriteStatus write_file_must_not_exist(const std::string& path, const std::string& contents) {
    const std::string tmp = make_temp_path(path);
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) return WriteStatus::IoError;
    const bool ok = write_all(fd, contents) && (::fsync(fd) == 0);
    const bool closed = (::close(fd) == 0);
    if (!ok || !closed) {
        (void)::unlink(tmp.c_str());
        return WriteStatus::IoError;
    }
    if (::link(tmp.c_str(), path.c_str()) == 0) {
        (void)::unlink(tmp.c_str());
        fsync_directory(parent_dir(path));
        return WriteStatus::Ok;
    }
    const int err = errno;
    (void)::unlink(tmp.c_str());
    if (err == EEXIST) return WriteStatus::Conflict;
    if (err == EPERM || err == ENOTSUP || err == EOPNOTSUPP || err == EXDEV) {
        // Fallback for filesystems without hard links.
        const int direct = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
        if (direct < 0) {
            return errno == EEXIST ? WriteStatus::Conflict : WriteStatus::IoError;
        }
        const bool dok = write_all(direct, contents) && (::fsync(direct) == 0);
        const bool dclosed = (::close(direct) == 0);
        if (!dok || !dclosed) {
            (void)::unlink(path.c_str());
            return WriteStatus::IoError;
        }
        fsync_directory(parent_dir(path));
        return WriteStatus::Ok;
    }
    return WriteStatus::IoError;
}

WriteStatus write_file_atomic_replace(const std::string& path, const std::string& contents) {
    const std::string tmp = make_temp_path(path);
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) return WriteStatus::IoError;
    const bool ok = write_all(fd, contents) && (::fsync(fd) == 0);
    const bool closed = (::close(fd) == 0);
    if (!ok || !closed) {
        (void)::unlink(tmp.c_str());
        return WriteStatus::IoError;
    }
    if (::rename(tmp.c_str(), path.c_str()) != 0) {
        (void)::unlink(tmp.c_str());
        return WriteStatus::IoError;
    }
    fsync_directory(parent_dir(path));
    return WriteStatus::Ok;
}

std::string archive_filename(const ArchivedTask& record) {
    std::string filename = record.archived.timestamp.value.substr(0, 19);
    std::replace(filename.begin(), filename.end(), ':', '-');
    filename += "--task-";
    filename += decimal(record.task.id.value);
    filename += ".json";
    return filename;
}

}  // namespace

std::string resolve_default_data_directory() {
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && xdg[0] != '\0') {
        return join_path(strip_trailing_slashes(xdg), "ck-utilities/todo");
    }
    if (const char* home = std::getenv("HOME"); home && home[0] != '\0') {
        return join_path(strip_trailing_slashes(home), ".config/ck-utilities/todo");
    }
    if (const struct passwd* pw = ::getpwuid(::getuid()); pw && pw->pw_dir && pw->pw_dir[0] != '\0') {
        return join_path(strip_trailing_slashes(pw->pw_dir), ".config/ck-utilities/todo");
    }
    return {};
}

std::string resolve_current_user_identity() {
    if (const struct passwd* pw = ::getpwuid(::getuid()); pw && pw->pw_name && pw->pw_name[0] != '\0') {
        return std::string(pw->pw_name);
    }
    if (const char* user = std::getenv("USER"); user && user[0] != '\0') {
        return std::string(user);
    }
    return "user";
}

PosixTodoRepository::PosixTodoRepository(std::string data_directory)
    : data_directory_(strip_trailing_slashes(std::move(data_directory))) {
    backup_directory_ = join_path(data_directory_, "backup");
    archive_directory_ = join_path(data_directory_, "archive");
    workspace_path_ = join_path(data_directory_, "todo.json");
}

TodoLoadResult PosixTodoRepository::load() {
    bool missing = false;
    const auto file = read_regular_file(workspace_path_, missing);
    if (missing) {
        return failure<LoadedWorkspace>(RepositoryErrorCode::Missing, "TODO workspace does not exist");
    }
    if (!file) {
        return failure<LoadedWorkspace>(RepositoryErrorCode::IoFailure, "TODO workspace could not be read");
    }
    auto decoded = decode_workspace(file->contents);
    if (!decoded) {
        return failure<LoadedWorkspace>(RepositoryErrorCode::InvalidData,
                                        "TODO workspace is invalid: " + decoded.error.diagnostic);
    }
    return TodoLoadResult::success(
        LoadedWorkspace{std::move(*decoded.value),
                        RepositoryRevision{content_fingerprint(file->contents, file->st)}});
}

TodoRevisionResult PosixTodoRepository::revision() {
    bool missing = false;
    const auto file = read_regular_file(workspace_path_, missing);
    if (missing) return TodoRevisionResult::success({});
    if (!file) {
        return failure<RepositoryRevision>(RepositoryErrorCode::IoFailure,
                                           "TODO workspace revision could not be read");
    }
    return TodoRevisionResult::success(
        RepositoryRevision{content_fingerprint(file->contents, file->st)});
}

TodoCommitResult PosixTodoRepository::commit(const RepositoryRevision& expected,
                                             const TodoWorkspace& workspace,
                                             IsoDate mutation_date) {
    if (!is_valid(mutation_date)) {
        return failure<RepositoryMutation>(RepositoryErrorCode::InvalidDate,
                                           "mutation date must be a real YYYY-MM-DD date");
    }
    if (!ensure_directories()) {
        return failure<RepositoryMutation>(RepositoryErrorCode::IoFailure,
                                           "TODO data directories could not be created");
    }

    bool missing = false;
    const auto current = read_regular_file(workspace_path_, missing);
    if (!missing && !current) {
        return failure<RepositoryMutation>(RepositoryErrorCode::IoFailure,
                                           "TODO workspace could not be read");
    }
    const RepositoryRevision actual =
        current ? RepositoryRevision{content_fingerprint(current->contents, current->st)}
                : RepositoryRevision{};
    if (actual != expected) {
        return failure<RepositoryMutation>(RepositoryErrorCode::Conflict, "workspace revision changed");
    }

    const auto encoded = encode_workspace(workspace);
    if (!encoded) {
        return failure<RepositoryMutation>(RepositoryErrorCode::InvalidData, encoded.error.diagnostic);
    }

    if (current) {
        auto decoded = decode_workspace(current->contents);
        if (!decoded) {
            return failure<RepositoryMutation>(RepositoryErrorCode::InvalidData,
                                               "existing TODO workspace is invalid: " + decoded.error.diagnostic);
        }
        if (decoded.value->snapshot() == workspace.snapshot()) {
            return TodoCommitResult::success(RepositoryMutation{actual, false});
        }
        const std::string backup_path = join_path(backup_directory_, mutation_date.value + ".json");
        struct stat bst{};
        if (::stat(backup_path.c_str(), &bst) != 0) {
            const WriteStatus bstatus = write_file_must_not_exist(backup_path, current->contents);
            if (bstatus == WriteStatus::Conflict) {
                bool bmissing = false;
                if (!read_regular_file(backup_path, bmissing)) {
                    return failure<RepositoryMutation>(RepositoryErrorCode::IoFailure,
                                                       "daily TODO backup path is not a readable file");
                }
            } else if (bstatus != WriteStatus::Ok) {
                return failure<RepositoryMutation>(RepositoryErrorCode::IoFailure,
                                                   "daily TODO backup could not be written");
            }
        }
    }

    // Re-verify revision immediately before replacing to catch concurrent writes.
    bool missing_after = false;
    const auto recheck = read_regular_file(workspace_path_, missing_after);
    if (!missing_after && !recheck) {
        return failure<RepositoryMutation>(RepositoryErrorCode::IoFailure,
                                           "TODO workspace could not be re-read before commit");
    }
    const RepositoryRevision actual_after =
        recheck ? RepositoryRevision{content_fingerprint(recheck->contents, recheck->st)}
                : RepositoryRevision{};
    if (actual_after != expected) {
        return failure<RepositoryMutation>(RepositoryErrorCode::Conflict,
                                           "workspace revision changed during commit");
    }

    const WriteStatus status = current ? write_file_atomic_replace(workspace_path_, *encoded.value)
                                       : write_file_must_not_exist(workspace_path_, *encoded.value);
    if (status == WriteStatus::Conflict) {
        return failure<RepositoryMutation>(RepositoryErrorCode::Conflict,
                                           "workspace revision changed during commit");
    }
    if (status != WriteStatus::Ok) {
        return failure<RepositoryMutation>(RepositoryErrorCode::IoFailure,
                                           "TODO workspace could not be written");
    }

    const auto new_rev = revision();
    if (!new_rev) {
        return failure<RepositoryMutation>(RepositoryErrorCode::IoFailure,
                                           "TODO workspace revision could not be read after commit");
    }
    return TodoCommitResult::success(RepositoryMutation{*new_rev.value, true});
}

TodoArchiveResult PosixTodoRepository::store_archive(const ArchivedTask& record) {
    if (!is_valid(record.archived.timestamp)) {
        return failure<RepositoryMutation>(RepositoryErrorCode::InvalidData,
                                           "archive timestamp must be canonical UTC");
    }
    if (!ensure_directories()) {
        return failure<RepositoryMutation>(RepositoryErrorCode::IoFailure,
                                           "TODO data directories could not be created");
    }
    const auto encoded = encode_archive_record(record);
    if (!encoded) {
        return failure<RepositoryMutation>(RepositoryErrorCode::InvalidData, encoded.error.diagnostic);
    }
    const std::string path = archive_path(record);
    const WriteStatus status = write_file_must_not_exist(path, *encoded.value);
    if (status == WriteStatus::Ok) {
        const auto current_revision = revision();
        return TodoArchiveResult::success(
            RepositoryMutation{current_revision ? *current_revision.value : RepositoryRevision{}, true});
    }
    if (status == WriteStatus::Conflict) {
        bool missing = false;
        const auto existing = read_regular_file(path, missing);
        if (existing && existing->contents == *encoded.value) {
            const auto current_revision = revision();
            return TodoArchiveResult::success(
                RepositoryMutation{current_revision ? *current_revision.value : RepositoryRevision{}, false});
        }
        return failure<RepositoryMutation>(RepositoryErrorCode::ArchiveConflict,
                                           "archive path already contains different task data");
    }
    return failure<RepositoryMutation>(RepositoryErrorCode::IoFailure,
                                       "TODO archive could not be written");
}

bool PosixTodoRepository::ensure_directories() {
    return mkdir_p(data_directory_) && mkdir_p(backup_directory_) && mkdir_p(archive_directory_);
}

std::string PosixTodoRepository::archive_path(const ArchivedTask& record) const {
    return join_path(archive_directory_, archive_filename(record));
}

}  // namespace ck::todo
