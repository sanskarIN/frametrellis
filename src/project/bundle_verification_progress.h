// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>

namespace ft::project_bundle {

struct VerificationProgress
{
    bool ready = false;
    int filesCompleted = 0;
    int totalFiles = 0;
    std::int64_t bytesRead = 0;
    std::int64_t bytesProcessed = 0;
    std::int64_t totalBytes = 0;
};

// Pure arithmetic; missing files count toward processed bytes, not bytes actually read.
class VerificationProgressTracker
{
public:
    [[nodiscard]] const VerificationProgress& state() const noexcept { return m_state; }

    [[nodiscard]] bool start(int files, std::int64_t bytes) noexcept
    {
        if (m_state.ready || files <= 0 || bytes < 0) {
            return false;
        }
        m_state.ready = true;
        m_state.totalFiles = files;
        m_state.totalBytes = bytes;
        return true;
    }

    [[nodiscard]] bool beginFile(std::int64_t expected) noexcept
    {
        if (!m_state.ready || m_active || m_state.filesCompleted >= m_state.totalFiles ||
            expected < 0 || expected > m_state.totalBytes - m_state.bytesProcessed) {
            return false;
        }
        if (m_state.filesCompleted == m_state.totalFiles - 1 &&
            expected != m_state.totalBytes - m_state.bytesProcessed) {
            return false;
        }
        m_expected = expected;
        m_read = 0;
        m_active = true;
        return true;
    }

    [[nodiscard]] bool advance(std::int64_t amount) noexcept
    {
        if (!m_active || amount <= 0 || amount > m_expected - m_read) {
            return false;
        }
        m_read += amount;
        m_state.bytesRead += amount;
        m_state.bytesProcessed += amount;
        return true;
    }

    [[nodiscard]] bool finishFile() noexcept
    {
        if (!m_active) {
            return false;
        }
        m_state.bytesProcessed += m_expected - m_read;
        ++m_state.filesCompleted;
        m_active = false;
        return true;
    }

    [[nodiscard]] bool complete() const noexcept
    {
        return m_state.ready && !m_active && m_state.filesCompleted == m_state.totalFiles &&
               m_state.bytesProcessed == m_state.totalBytes;
    }

private:
    VerificationProgress m_state;
    std::int64_t m_expected = 0;
    std::int64_t m_read = 0;
    bool m_active = false;
};

} // namespace ft::project_bundle
