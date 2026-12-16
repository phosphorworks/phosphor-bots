// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

#include <unistd.h>

/// A temporary folder of one test, removed at its end.
struct TestDir
{
    std::filesystem::path path;

    explicit TestDir(const std::string& name)
    {
        // mkdtemp makes a folder that did not exist: a folder that an earlier run left is never used again.
        std::string made = (std::filesystem::temp_directory_path() / ("nocti-" + name + "-XXXXXX")).string();
        if (!::mkdtemp(made.data()))
            throw std::runtime_error("no temporary folder: " + made);
        path = made;
    }
    ~TestDir()
    {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
    std::string file(const std::string& name) const
    {
        return (path / name).string();
    }
    /// Makes the folder @p relative (and those above it), and gives its path.
    std::string dir(const std::string& relative) const
    {
        std::filesystem::create_directories(path / relative);
        return (path / relative).string();
    }
    void write(const std::string& relative, const std::string& text) const
    {
        std::filesystem::create_directories((path / relative).parent_path());
        std::ofstream(path / relative) << text;
    }
};
