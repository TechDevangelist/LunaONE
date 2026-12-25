// LunaNX-Origin: KazaR-RooT | urn:uuid:57e9877e-564c-4275-ae2a-a70f276bfbed | unit=6e9bdaac5ae8df974073
// Project origin: https://github.com/kazar-root/LunaNX (third-party notices remain applicable).

#pragma once

#include <cstdio>
#include <fstream>
#include <string>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace lunanx::storage
{

// FAT-backed libnx filesystems may reject rename() when the destination exists.
// Move the old file aside, install the complete temporary file, then clean up.
inline bool ReplaceWithTemporaryFile(const std::string& temporary_path, const std::string& destination_path,
                                     const std::string& contents)
{
#if defined(_WIN32)
    const int temporary_length = MultiByteToWideChar(CP_UTF8, 0, temporary_path.c_str(), -1, nullptr, 0);
    const int destination_length = MultiByteToWideChar(CP_UTF8, 0, destination_path.c_str(), -1, nullptr, 0);
    if (temporary_length <= 0 || destination_length <= 0)
    {
        std::remove(temporary_path.c_str());
        return false;
    }
    std::wstring temporary(temporary_length, L'\0');
    std::wstring destination(destination_length, L'\0');
    if (MultiByteToWideChar(CP_UTF8, 0, temporary_path.c_str(), -1, temporary.data(), temporary_length) <= 0 ||
        MultiByteToWideChar(CP_UTF8, 0, destination_path.c_str(), -1, destination.data(), destination_length) <= 0)
    {
        std::remove(temporary_path.c_str());
        return false;
    }
    if (MoveFileExW(temporary.c_str(), destination.c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;

    DeleteFileW(destination.c_str());
    if (MoveFileW(temporary.c_str(), destination.c_str()))
        return true;

    // Some MinGW builds cannot replace a file that is still represented by
    // the CRT's cached metadata. Fall back to a direct destination rewrite.
    std::ofstream direct(destination_path, std::ios::binary | std::ios::trunc);
    if (direct.is_open())
    {
        direct << contents;
        if (direct.good())
        {
            direct.close();
            std::remove(temporary_path.c_str());
            return true;
        }
    }
    std::remove(temporary_path.c_str());
    return false;
#else
    const std::string backup_path = destination_path + ".bak";
    std::remove(backup_path.c_str());
    if (std::rename(temporary_path.c_str(), destination_path.c_str()) == 0)
        return true;

    if (std::rename(destination_path.c_str(), backup_path.c_str()) != 0)
    {
        std::remove(temporary_path.c_str());
        return false;
    }

    if (std::rename(temporary_path.c_str(), destination_path.c_str()) == 0)
    {
        std::remove(backup_path.c_str());
        return true;
    }

    // Keep the last known-good settings when installing the new file fails.
    std::rename(backup_path.c_str(), destination_path.c_str());
    std::remove(temporary_path.c_str());
    return false;
#endif
}

} // namespace lunanx::storage

namespace lunanx
{

inline bool WriteFileAtomically(const std::string& path, const std::string& contents)
{
    const std::string temporary_path = path + ".tmp";
    {
        std::ofstream stream(temporary_path, std::ios::binary | std::ios::trunc);
        if (!stream.is_open())
            return false;
        stream << contents;
        if (!stream.good())
            return false;
    }
    return storage::ReplaceWithTemporaryFile(temporary_path, path, contents);
}

} // namespace lunanx
