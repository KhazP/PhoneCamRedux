#include "playout_buffer.h"
#include <algorithm>

namespace phonecam {

PlayoutBuffer::PlayoutBuffer(int targetDelayMs) : targetDelayMs_(targetDelayMs) {}

void PlayoutBuffer::push(std::vector<uint8_t> data, uint32_t rtpTimestamp, bool complete, uint32_t captureTimestampUs) {
    std::lock_guard<std::mutex> lock(mutex_);
    PlayoutFrame frame;
    frame.data = std::move(data);
    frame.rtpTimestamp = rtpTimestamp;
    frame.complete = complete;
    frame.captureTimestampUs = captureTimestampUs;
    frame.arrivalTime = std::chrono::steady_clock::now();

    if (!hasBase_) {
        hasBase_ = true;
        baseRtpTimestamp_ = rtpTimestamp;
        basePlayoutTime_ = frame.arrivalTime + std::chrono::milliseconds(targetDelayMs_);
        frame.playoutTime = basePlayoutTime_;
    } else {
        int32_t diffPts = static_cast<int32_t>(rtpTimestamp - baseRtpTimestamp_);
        double offsetMs = diffPts / 90.0;
        if (offsetMs < -5000.0 || offsetMs > 10000.0) {
            baseRtpTimestamp_ = rtpTimestamp;
            basePlayoutTime_ = frame.arrivalTime + std::chrono::milliseconds(targetDelayMs_);
            frame.playoutTime = basePlayoutTime_;
        } else {
            frame.playoutTime = basePlayoutTime_ + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double, std::milli>(offsetMs));
        }
    }

    if (queue_.size() > 30) {
        queue_.erase(queue_.begin());
    }

    auto it = std::upper_bound(queue_.begin(), queue_.end(), rtpTimestamp,
        [](uint32_t ts, const PlayoutFrame& f) {
            return static_cast<int32_t>(ts - f.rtpTimestamp) < 0;
        });
    queue_.insert(it, std::move(frame));
    cond_.notify_one();
}

bool PlayoutBuffer::pop(PlayoutFrame& frame, std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (queue_.empty()) {
        cond_.wait_for(lock, timeout);
    }
    if (queue_.empty()) {
        return false;
    }
    
    auto now = std::chrono::steady_clock::now();
    if (now >= queue_.front().playoutTime) {
        frame = std::move(queue_.front());
        queue_.erase(queue_.begin());
        return true;
    }
    
    auto waitTime = queue_.front().playoutTime - now;
    if (waitTime > timeout) {
        waitTime = timeout;
    }
    cond_.wait_for(lock, waitTime);
    
    now = std::chrono::steady_clock::now();
    if (!queue_.empty() && now >= queue_.front().playoutTime) {
        frame = std::move(queue_.front());
        queue_.erase(queue_.begin());
        return true;
    }
    return false;
}

void PlayoutBuffer::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    queue_.clear();
    hasBase_ = false;
}

void PlayoutBuffer::setTargetDelay(int delayMs) {
    std::lock_guard<std::mutex> lock(mutex_);
    targetDelayMs_ = delayMs;
    hasBase_ = false;
}

} // namespace phonecam
