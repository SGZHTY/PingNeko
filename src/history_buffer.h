#pragma once

#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

struct HistoryPoint {
    uint64_t tickMs = 0;      // GetTickCount64()
    double netRx = 0.0;       // Physical NIC download (bytes/sec)
    double netTx = 0.0;       // Physical NIC upload (bytes/sec)
    double vpnRx = 0.0;       // Proxy download or combined throughput (bytes/sec)
    double vpnTx = 0.0;       // Proxy upload (bytes/sec, when split mode active)
    bool vpnSplit = false;
    int directMs = -1;        // -1 timeout, -2 disabled
    int proxyMs = -1;         // -1 timeout, -2 proxy off
};

class HistoryBuffer {
public:
    explicit HistoryBuffer(size_t maxPoints = 600) : maxPoints_(maxPoints) {}

    void Push(const HistoryPoint& pt) {
        std::lock_guard<std::mutex> lk(mu_);
        points_.push_back(pt);
        while (points_.size() > maxPoints_) {
            points_.pop_front();
        }
    }

    // Returns up to `count` most recent points in chronological order (oldest -> newest).
    std::vector<HistoryPoint> GetRecent(size_t count) const {
        std::lock_guard<std::mutex> lk(mu_);
        if (points_.empty()) return {};
        size_t n = (count < points_.size()) ? count : points_.size();
        size_t start = points_.size() - n;
        return std::vector<HistoryPoint>(points_.begin() + static_cast<ptrdiff_t>(start), points_.end());
    }

    size_t Size() const {
        std::lock_guard<std::mutex> lk(mu_);
        return points_.size();
    }

private:
    mutable std::mutex mu_;
    std::deque<HistoryPoint> points_;
    size_t maxPoints_;
};
