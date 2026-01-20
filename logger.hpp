#pragma once

#include <iostream>
#include <mutex>
#include <chrono>
#include <iomanip>
#include <sstream>

class Logger {
public:
    static void log(const std::string& message) {
        std::lock_guard<std::mutex> lock(mutex_);
        std::cout << get_timestamp() << " " << message << std::endl;
    }
    
    template<typename... Args>
    static void log(Args... args) {
        std::lock_guard<std::mutex> lock(mutex_);
        std::cout << get_timestamp() << " ";
        (std::cout << ... << args) << std::endl;
    }
    
private:
    static std::string get_timestamp() {
        auto now = std::chrono::system_clock::now();
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            now.time_since_epoch()
        ).count();
        
        // Форматируем как секунды.миллисекунды
        uint64_t seconds = ms / 1000;
        uint64_t millis = ms % 1000;
        
        std::ostringstream oss;
        oss << "[" << seconds << "." << std::setfill('0') << std::setw(3) << millis << "s]";
        return oss.str();
    }
    
    static inline std::mutex mutex_;
};

