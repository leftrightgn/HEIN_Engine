#pragma once
#include <windows.h>
#include <psapi.h>
#include <fstream>
#include <string>
#include <iomanip>
#include <cstdio>
#pragma comment(lib, "psapi.lib")

namespace HEIN
{
    class MemoryProfiler
    {
    public:
        std::ofstream m_logFile;
        float m_timer = 0.0f;
        float m_logInterval = 1.0f;
        float m_totalTime = 0.0f;
        double m_lastPrivateMB = 0.0;
        double m_currentWorkingSetMB = 0.0;
        double m_peakWorkingSetMB = 0.0;
        double m_peakPrivateCommitMB = 0.0;
        bool m_initialized = false;
        bool m_enabled = false;

        MemoryProfiler() = default;
        ~MemoryProfiler() { Shutdown(); }

        void Initialize(const std::string& filename = "memory_profile.csv")
        {
            m_logFile.open(filename, std::ios::out | std::ios::trunc);
            if (m_logFile.is_open())
            {
                m_logFile << "TimeSec,WorkingSetMB,PeakWorkingSetMB,PrivateCommitMB,DeltaPrivateMB\n";
                m_logFile.flush();
                m_initialized = true;
            }
        }

        void Update(float deltaTime)
        {
            if (!m_enabled) return;
            if (!m_initialized)
            {
                Initialize();
            }

            m_totalTime += deltaTime;
            m_timer += deltaTime;
            if (m_timer >= m_logInterval)
            {
                m_timer -= m_logInterval;
                LogSnapshot();
            }
        }

        void LogSnapshot()
        {
            if (!m_initialized) return;

            PROCESS_MEMORY_COUNTERS_EX pmc = {};
            pmc.cb = sizeof(pmc);
            if (K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof(pmc)))
            {
                double workingSetMB = static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
                double peakWorkingSetMB = static_cast<double>(pmc.PeakWorkingSetSize) / (1024.0 * 1024.0);
                double privateCommitMB = static_cast<double>(pmc.PrivateUsage) / (1024.0 * 1024.0);
                double deltaPrivateMB = (m_lastPrivateMB > 0.0) ? (privateCommitMB - m_lastPrivateMB) : 0.0;

                if (peakWorkingSetMB > m_peakWorkingSetMB) m_peakWorkingSetMB = peakWorkingSetMB;
                if (privateCommitMB > m_peakPrivateCommitMB) m_peakPrivateCommitMB = privateCommitMB;
                m_lastPrivateMB = privateCommitMB;
                m_currentWorkingSetMB = workingSetMB;

                m_logFile << std::fixed << std::setprecision(2) << m_totalTime << "," << workingSetMB << "," << peakWorkingSetMB << "," << privateCommitMB << "," << deltaPrivateMB << "\n";
                m_logFile.flush();

                char debugString[256];
                snprintf(debugString, sizeof(debugString), "[MEMORY] Time: %.1fs | WorkingSet: %.2f MB (Peak: %.2f MB) | PrivateCommit: %.2f MB | Delta: %+.2f MB\n", m_totalTime, workingSetMB, peakWorkingSetMB, privateCommitMB, deltaPrivateMB);
                OutputDebugStringA(debugString);
            }
        }

        void Shutdown()
        {
            if (m_initialized)
            {
                char summary[256];
                snprintf(summary, sizeof(summary), "[MEMORY] Summary: Total Time: %.2f, Peak WS: %.2fMB, Peak PC: %.2fMB\n", m_totalTime, m_peakWorkingSetMB, m_peakPrivateCommitMB);
                OutputDebugStringA(summary);
                m_logFile << summary << "\n";
                m_logFile.close();
                m_initialized = false;
            }
        }

        void SetEnabled(bool enabled)
        {
            if (m_enabled == enabled) return;
            m_enabled = enabled;
            if (m_enabled)
            {
                Initialize();
            }
            else
            {
                Shutdown();
            }
        }

        bool IsEnabled() const noexcept { return m_enabled; }
        double GetWorkingSetMB() const noexcept { return m_currentWorkingSetMB; }
        double GetPeakWorkingSetMB() const noexcept { return m_peakWorkingSetMB; }
    };
}
