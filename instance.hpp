#pragma once

#include "iinstance.hpp"
#include "instance_context.hpp"
#include "result.hpp"
#include "logger.hpp"
#include "inetwork.hpp"
#include "network.hpp"
#include "idata_source.hpp"
#include "data_source.hpp"
#include "irouting.hpp"
#include "routing.hpp"
#include "idata_verifier.hpp"
#include "data_verifier.hpp"
#include "net_data.hpp"
#include "gossip_data.hpp"
#include "network_message.hpp"
#include "config.hpp"
#include <memory>
#include <sstream>
#include <atomic>
#include <variant>
#include <set>
#include <map>
#include <mutex>

class Instance : public IInstance, public std::enable_shared_from_this<Instance> {
public:
    Instance(const Instance&) = delete;
    Instance& operator=(const Instance&) = delete;
    
    Instance(Instance&&) noexcept = default;
    Instance& operator=(Instance&&) noexcept = default;
    
    static Result<std::shared_ptr<Instance>, Error> create(const InstanceContext& context) {
        if (context.current_index >= context.nodes.size()) {
            return Result<std::shared_ptr<Instance>, Error>::Err(
                Error("Index out of bounds")
            );
        }
        
        try {
            auto instance = std::shared_ptr<Instance>(new Instance(context));
            return Result<std::shared_ptr<Instance>, Error>::Ok(instance);
        } catch (const std::exception& e) {
            return Result<std::shared_ptr<Instance>, Error>::Err(
                Error(std::string("Failed to create instance: ") + e.what())
            );
        }
    }
    
    Task run() override {
        // Получаем shared_ptr на себя через enable_shared_from_this
        auto completion_flag = std::make_shared<std::atomic<bool>>(false);
        completion_flag_ = completion_flag;
        return run_impl(shared_from_this(), completion_flag);
    }
    
    std::shared_ptr<std::atomic<bool>> get_completion_flag() const {
        return completion_flag_;
    }
    
private:
    explicit Instance(const InstanceContext& context) 
        : context_(context)
        , network_(Network::create(context))
        , data_source_(std::make_unique<DataSource>(context.current_index, context.nodes.size()))
        , routing_(std::make_unique<Routing>(context.nodes.size(), Config::kChunkSize, Config::kRecoveryRatio))
        , data_verifier_(std::make_unique<DataVerifier>(context.current_index, context.nodes.size())) {
    }
    
    Task run_impl(std::shared_ptr<Instance> /*self*/, std::shared_ptr<std::atomic<bool>> completion_flag) {
        const auto& node = context_.nodes[context_.current_index];
        std::ostringstream oss;
        oss << "Starting instance for node " << context_.current_index 
            << ": " << node.ip << ":" << node.port;
        Logger::log(oss.str());
        
        // Flags for coordination
        auto running = std::make_shared<std::atomic<bool>>(true);
        
        // Start thread for DataSource
        // DataSource now uses blocking nanosleep, so polling is not needed
        std::thread data_source_thread([this, running]() {
            while (running->load()) {
                try {
                    // Wait for data from DataSource (blocking call)
                    auto task = data_source_->wait_for_data();
                    
                    // DataSource coroutine executes synchronously with blocking sleep
                    // After return task is already completed
                    
                    if (!running->load()) break;
                    
                    if (task.handle_.promise().exception_) {
                        continue;
                    }
                    
                    auto data_opt = std::move(task.handle_.promise().value_);
                    if (data_opt) {
                        handle_generated_data(*data_opt);
                    }
                    
                } catch (const std::exception& e) {
                    Logger::log("Node ", context_.current_index, ": DataSource error: ", e.what());
                }
            }
        });
        
        // Main loop for reading from Network (blocking recvfrom)
        while (running->load()) {
            try {
                // Blocking read from network
                auto read_result = co_await network_->read();
                
                Logger::log("Node ", context_.current_index, ": got network data, size=", read_result.data.size());
                
                // Process data from Network
                handle_network_data(read_result);
                
            } catch (const std::exception& e) {
                std::ostringstream err_msg;
                err_msg << "Error reading from network on node " << context_.current_index 
                        << ": " << e.what();
                Logger::log(err_msg.str());
            }
        }
        
        running->store(false);
        if (data_source_thread.joinable()) {
            data_source_thread.join();
        }
        
        completion_flag->store(true);
        co_return;
    }
    
    void handle_generated_data(const GeneratedData& data) {
        Logger::log("Node ", context_.current_index, 
                   ": Processing generated data for slot ", data.slot,
                   " (", data.data.size(), " bytes)");
        
        if (context_.mode == NetworkMode::Gossip && context_.gossip_config) {
            // Gossip mode: send complete data to selected targets
            handle_generated_data_gossip(data);
        } else {
            // Erasure coding mode: split into chunks
            handle_generated_data_erasure(data);
        }
    }
    
    void handle_generated_data_erasure(const GeneratedData& data) {
        // Encode data using Routing
        auto chunks = routing_->encode_data(
            data.data,
            data.slot,
            static_cast<uint32_t>(context_.current_index)
        );
        
        Logger::log("Node ", context_.current_index, 
                   ": Created ", chunks.size(), " chunks for slot ", data.slot);
        
        // Send chunks in round-robin, starting from next index
        for (size_t i = 0; i < chunks.size(); ++i) {
            size_t target_node = Config::calculate_target_node(
                i, 
                context_.current_index, 
                context_.nodes.size()
            );
            
            // Serialize via NetworkMessageCodec
            NetworkMessage message = chunks[i];
            auto serialized = NetworkMessageCodec::serialize(message);
            
            if (!network_->write(target_node, serialized)) {
                Logger::log("Node ", context_.current_index, 
                           ": Failed to send chunk ", i, " to node ", target_node);
            }
        }
    }
    
    void handle_generated_data_gossip(const GeneratedData& data) {
        const auto& config = *context_.gossip_config;
        
        // Get list of neighbors
        auto neighbours = Config::calculate_neighbours(
            context_.current_index,
            config.neighbours,
            context_.nodes.size()
        );
        
        // Select random targets from neighbors for this slot
        auto targets = Config::select_targets_for_slot(
            neighbours,
            config.targets,
            data.slot,
            context_.current_index
        );
        
        Logger::log("Node ", context_.current_index, 
                   ": Gossip mode - sending to ", targets.size(), " targets for slot ", data.slot);
        
        // Create GossipData
        GossipData gossip_data;
        gossip_data.slot = data.slot;
        gossip_data.source_node = static_cast<uint32_t>(context_.current_index);
        gossip_data.original_size = static_cast<uint32_t>(data.data.size());
        gossip_data.data = data.data;
        
        // Serialize via NetworkMessageCodec
        NetworkMessage message = gossip_data;
        auto serialized = NetworkMessageCodec::serialize(message);
        
        // Mark ourselves as source (to avoid sending back)
        mark_sent(data.slot, static_cast<uint32_t>(context_.current_index), context_.current_index);
        
        // Send to selected targets
        for (size_t target : targets) {
            if (try_mark_sent(data.slot, static_cast<uint32_t>(context_.current_index), target)) {
                Logger::log("Node ", context_.current_index, 
                           ": Sending gossip data to node ", target);
                
                if (!network_->write(target, serialized)) {
                    Logger::log("Node ", context_.current_index, 
                               ": Failed to send gossip data to node ", target);
                }
            } else {
                Logger::log("Node ", context_.current_index, 
                           ": Skipping node ", target, " (already sent)");
            }
        }
    }
    
    void handle_network_data(const NetworkReadResult& read_result) {
        // Deserialize message via NetworkMessageCodec
        auto message_opt = NetworkMessageCodec::deserialize(read_result.data);
        
        if (!message_opt) {
            Logger::log("Node ", context_.current_index, ": Failed to deserialize network message");
            return;
        }
        
        // Process depending on type
        std::visit([this, &read_result](auto&& msg) {
            using T = std::decay_t<decltype(msg)>;
            if constexpr (std::is_same_v<T, NetData>) {
                handle_erasure_data(read_result, msg);
            } else if constexpr (std::is_same_v<T, GossipData>) {
                handle_gossip_data(read_result, msg);
            }
        }, *message_opt);
    }
    
    void handle_erasure_data(const NetworkReadResult& read_result, const NetData& net_data) {
        Logger::log("Node ", context_.current_index, 
                   ": Received shard ", net_data.shard_index, 
                   " for slot ", net_data.slot, 
                   " from source node ", net_data.source_node);
        
        // Pass to DataVerifier
        data_verifier_->add_chunk(net_data);
        
        // Check if need to forward to other nodes
        // If data received from creator node, forward to all others
        if (read_result.sender_index && 
            *read_result.sender_index == net_data.source_node) {
            
            Logger::log("Node ", context_.current_index, 
                       ": Forwarding shard ", net_data.shard_index, 
                       " from source node ", net_data.source_node);
            
            // Forward to all except ourselves and source
            for (size_t i = 0; i < context_.nodes.size(); ++i) {
                if (i != context_.current_index && i != net_data.source_node) {
                    if (!network_->write(i, read_result.data)) {
                        Logger::log("Node ", context_.current_index, 
                                   ": Failed to forward chunk to node ", i);
                    }
                }
            }
        }
    }
    
    void handle_gossip_data(const NetworkReadResult& read_result, const GossipData& gossip_data) {
        Logger::log("Node ", context_.current_index, 
                   ": Received gossip data for slot ", gossip_data.slot, 
                   " from source node ", gossip_data.source_node,
                   " (", gossip_data.data.size(), " bytes)");
        
        // Mark receipt from sender and from ourselves
        if (read_result.sender_index) {
            mark_sent(gossip_data.slot, gossip_data.source_node, *read_result.sender_index);
        }
        mark_sent(gossip_data.slot, gossip_data.source_node, context_.current_index);
        
        // Clean up old records
        cleanup_old_gossip_state(gossip_data.slot);
        
        // Verify data directly (without erasure coding)
        bool valid = verify_gossip_data(gossip_data);
        if (valid) {
            Logger::log("Node ", context_.current_index, 
                       ": Gossip data verified successfully for slot ", gossip_data.slot);
        }
        
        // Forward data to our targets (if gossip mode)
        if (context_.mode == NetworkMode::Gossip && context_.gossip_config) {
            forward_gossip_data(gossip_data);
        }
    }
    
    void forward_gossip_data(const GossipData& gossip_data) {
        const auto& config = *context_.gossip_config;
        
        // Get list of neighbors
        auto neighbours = Config::calculate_neighbours(
            context_.current_index,
            config.neighbours,
            context_.nodes.size()
        );
        
        // Select targets for forwarding (same seed as when sending)
        auto targets = Config::select_targets_for_slot(
            neighbours,
            config.targets,
            gossip_data.slot,
            context_.current_index
        );
        
        // Serialize data via NetworkMessageCodec
        NetworkMessage message = gossip_data;
        auto serialized = NetworkMessageCodec::serialize(message);
        
        size_t sent_count = 0;
        
        // Forward to targets that we haven't sent to yet
        for (size_t target : targets) {
            if (try_mark_sent(gossip_data.slot, gossip_data.source_node, target)) {
                Logger::log("Node ", context_.current_index, 
                           ": Forwarding gossip data to node ", target);
                
                if (!network_->write(target, serialized)) {
                    Logger::log("Node ", context_.current_index, 
                               ": Failed to forward gossip data to node ", target);
                } else {
                    sent_count++;
                }
            } else {
                Logger::log("Node ", context_.current_index, 
                           ": Skipping forward to node ", target, " (already handled)");
            }
        }
        
        Logger::log("Node ", context_.current_index, 
                   ": Forwarded gossip data to ", sent_count, " nodes");
    }
    
    bool verify_gossip_data(const GossipData& gossip_data) const {
        // Check that data matches test pattern (increment)
        if (gossip_data.data.size() != Config::kDataSize) {
            Logger::log("Node ", context_.current_index, ": Gossip data size mismatch: ", 
                       gossip_data.data.size(), " vs expected ", Config::kDataSize);
            return false;
        }
        
        const uint32_t* data_ptr = reinterpret_cast<const uint32_t*>(gossip_data.data.data());
        size_t word_count = Config::kDataSize / sizeof(uint32_t);
        
        for (size_t i = 0; i < word_count; ++i) {
            if (data_ptr[i] != static_cast<uint32_t>(i)) {
                Logger::log("Node ", context_.current_index, ": Gossip data mismatch at word ", i, 
                           ": ", data_ptr[i], " vs expected ", i);
                return false;
            }
        }
        
        return true;
    }
    
    // Key for tracking transmissions in gossip mode: (slot, source_node)
    struct GossipKey {
        uint64_t slot;
        uint32_t source_node;
        
        bool operator<(const GossipKey& other) const {
            if (slot != other.slot) return slot < other.slot;
            return source_node < other.source_node;
        }
    };
    
    // For each (slot, source_node) store set of nodes we sent data to
    // or received from (to avoid sending again)
    std::map<GossipKey, std::set<size_t>> gossip_sent_to_;
    mutable std::mutex gossip_mutex_;
    
    // Check and add node to sent list
    // Returns true if can send (haven't sent yet)
    bool try_mark_sent(uint64_t slot, uint32_t source_node, size_t target_node) {
        std::lock_guard<std::mutex> lock(gossip_mutex_);
        GossipKey key{slot, source_node};
        auto& sent_set = gossip_sent_to_[key];
        
        if (sent_set.count(target_node) > 0) {
            return false;  // Already sent
        }
        
        sent_set.insert(target_node);
        return true;
    }
    
    // Mark node as sent (without check)
    void mark_sent(uint64_t slot, uint32_t source_node, size_t target_node) {
        std::lock_guard<std::mutex> lock(gossip_mutex_);
        GossipKey key{slot, source_node};
        gossip_sent_to_[key].insert(target_node);
    }
    
    // Check if already sent
    bool was_sent(uint64_t slot, uint32_t source_node, size_t target_node) const {
        std::lock_guard<std::mutex> lock(gossip_mutex_);
        GossipKey key{slot, source_node};
        auto it = gossip_sent_to_.find(key);
        if (it == gossip_sent_to_.end()) {
            return false;
        }
        return it->second.count(target_node) > 0;
    }
    
    // Cleanup old records (for memory economy)
    void cleanup_old_gossip_state(uint64_t current_slot) {
        std::lock_guard<std::mutex> lock(gossip_mutex_);
        // Remove records older than 10 slots
        for (auto it = gossip_sent_to_.begin(); it != gossip_sent_to_.end(); ) {
            if (it->first.slot + 10 < current_slot) {
                it = gossip_sent_to_.erase(it);
            } else {
                ++it;
            }
        }
    }
    
    InstanceContext context_;
    std::shared_ptr<INetwork> network_;
    std::unique_ptr<IDataSource> data_source_;
    std::unique_ptr<IRouting> routing_;
    std::unique_ptr<IDataVerifier> data_verifier_;
    std::shared_ptr<std::atomic<bool>> completion_flag_;
};
