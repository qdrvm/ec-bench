#pragma once

#include "idata_source.hpp"
#include "config.hpp"
#include "logger.hpp"
#include <chrono>
#include <thread>
#include <atomic>
#include <time.h>

class DataSource : public IDataSource {
public:
    DataSource(size_t node_index, size_t node_count, size_t data_size, size_t additional_generators = 0)
        : node_index_(node_index)
        , node_count_(node_count)
        , data_size_(data_size)
        , additional_generators_(additional_generators)
        , stop_flag_(false) {
    }
    
    ~DataSource() {
        stop_flag_ = true;
    }
    
    DataTask wait_for_data() override {
        return wait_for_data_impl();
    }
    
    uint64_t get_current_slot() const override {
        auto now = std::chrono::system_clock::now();
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            now.time_since_epoch()
        ).count();
        return Config::calculate_slot(static_cast<uint64_t>(ms));
    }
    
    // Calculate milliseconds until next slot starts
    uint64_t get_ms_until_next_slot() const {
        auto now = std::chrono::system_clock::now();
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            now.time_since_epoch()
        ).count();
        
        uint64_t current_slot = Config::calculate_slot(static_cast<uint64_t>(ms));
        uint64_t next_slot_start_ms = (current_slot + 1) * Config::kSlotDurationMs;
        
        return next_slot_start_ms - static_cast<uint64_t>(ms);
    }
    
    void stop() {
        stop_flag_ = true;
    }
    
private:
    // Awaiter for waiting for next slot start
    // Uses blocking nanosleep instead of polling
    struct SlotAwaiter {
        DataSource* source_;
        uint64_t target_slot_;
        
        SlotAwaiter(DataSource* src, uint64_t target) 
            : source_(src), target_slot_(target) {}
        
        bool await_ready() const noexcept {
            return source_->stop_flag_.load() || 
                   source_->get_current_slot() >= target_slot_;
        }
        
        void await_suspend(std::coroutine_handle<> h) {
            // Calculate time until next slot and do blocking sleep
            // This works well with Shadow as it's a single system call
            uint64_t ms_to_wait = source_->get_ms_until_next_slot();
            
            if (ms_to_wait > 0 && !source_->stop_flag_.load()) {
                Logger::log("Node ", source_->node_index_, ": DataSource waiting for slot ", target_slot_);
                
                // Use nanosleep for blocking wait
                struct timespec ts;
                ts.tv_sec = ms_to_wait / 1000;
                ts.tv_nsec = (ms_to_wait % 1000) * 1000000;
                
                nanosleep(&ts, nullptr);
                
                Logger::log("Node ", source_->node_index_, ": DataSource woke up at slot ", 
                           source_->get_current_slot());
            }
            
            // Resume coroutine right after sleep
            h.resume();
        }
        
        void await_resume() noexcept {}
    };
    
    DataTask wait_for_data_impl() {
        while (!stop_flag_.load()) {
            // Get current slot
            uint64_t current_slot = get_current_slot();
            uint64_t next_slot = current_slot + 1;
            
            // Wait for next slot start (blocking sleep)
            co_await SlotAwaiter(this, next_slot);
            
            if (stop_flag_.load()) {
                co_return std::nullopt;
            }
            
            current_slot = get_current_slot();
            
            // Check if this node should generate data
            if (Config::is_generator(node_index_, current_slot, node_count_, additional_generators_)) {
                Logger::log("Node ", node_index_, ": Generating data for slot ", current_slot);
                
                // Generate test data
                std::vector<uint8_t> data(data_size_);
                
                // Fill data with increment
                uint32_t* data_ptr = reinterpret_cast<uint32_t*>(data.data());
                size_t word_count = data_size_ / sizeof(uint32_t);
                
                for (size_t i = 0; i < word_count; ++i) {
                    data_ptr[i] = static_cast<uint32_t>(i);
                }
                
                co_return GeneratedData{current_slot, std::move(data)};
            }
        }
        
        co_return std::nullopt;
    }
    
    size_t node_index_;
    size_t node_count_;
    size_t data_size_;
    size_t additional_generators_;
    std::atomic<bool> stop_flag_;
};
