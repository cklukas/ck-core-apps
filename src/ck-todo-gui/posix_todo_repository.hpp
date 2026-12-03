// Copyright (c) 2026 C. Klukas. All rights reserved.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <string>

#include "todo_codec.hpp"
#include "todo_repository.hpp"

namespace ck::todo {

std::string resolve_default_data_directory();
std::string resolve_current_user_identity();

class PosixTodoRepository final : public TodoRepository {
public:
    explicit PosixTodoRepository(std::string data_directory);

    const std::string& data_directory() const noexcept { return data_directory_; }
    const std::string& workspace_path() const noexcept { return workspace_path_; }
    const std::string& backup_directory() const noexcept { return backup_directory_; }
    const std::string& archive_directory() const noexcept { return archive_directory_; }

    TodoLoadResult load() override;
    TodoRevisionResult revision() override;
    TodoCommitResult commit(const RepositoryRevision& expected,
                            const TodoWorkspace& workspace,
                            IsoDate mutation_date) override;
    TodoArchiveResult store_archive(const ArchivedTask& record) override;

private:
    bool ensure_directories();
    std::string archive_path(const ArchivedTask& record) const;

    std::string data_directory_;
    std::string backup_directory_;
    std::string archive_directory_;
    std::string workspace_path_;
};

}  // namespace ck::todo
