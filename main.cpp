#include <iostream>
#include <fstream>
#include <vector>
#include <memory>
#include <future>
#include <thread>
#include <chrono>
#include <optional>
#include <csignal>
#include <cstring>
#include "node.hpp"
#include "logger.hpp"
#include "instance.hpp"
#include "iinstance.hpp"
#include "instance_context.hpp"
#include "result.hpp"
#include <nlohmann/json.hpp>

using json = nlohmann::json;

// Command line parameters
struct CommandLineArgs {
    std::string config_path;
    std::optional<size_t> node_index;
    std::optional<size_t> neighbours;
    std::optional<size_t> targets;
    bool use_bitfields = false;  // Enable bitfield mode (new mode)
    std::optional<size_t> additional_generators;  // Number of additional generators (K)
    std::optional<size_t> data_size;  // Data size in bytes
};

// Global flag for graceful shutdown
std::atomic<bool> g_running{true};

void signal_handler(int signal) {
    Logger::log("Received signal ", signal, ", shutting down...");
    g_running = false;
}

std::vector<Node> parse_nodes_from_json(const std::string& filepath) {
    std::ifstream file(filepath);
    if (!file.is_open()) {
        throw std::runtime_error("Failed to open file: " + filepath);
    }
    
    json j;
    file >> j;
    
    if (!j.is_array()) {
        throw std::runtime_error("JSON file must contain an array");
    }
    
    std::vector<Node> nodes;
    nodes.reserve(j.size());
    
    for (const auto& item : j) {
        if (!item.contains("ip") || !item.contains("port")) {
            throw std::runtime_error("Each node must have 'ip' and 'port' fields");
        }
        
        Node node;
        node.ip = item["ip"].get<std::string>();
        node.port = item["port"].get<int>();
        nodes.push_back(node);
    }
    
    return nodes;
}

void print_usage(const char* program_name) {
    std::cerr << "Usage: " << program_name << " <path_to_json_file> [options]" << std::endl;
    std::cerr << std::endl;
    std::cerr << "Arguments:" << std::endl;
    std::cerr << "  path_to_json_file  Path to JSON file with node list" << std::endl;
    std::cerr << std::endl;
    std::cerr << "Options:" << std::endl;
    std::cerr << "  <node_index>       Index of this node (simulates entire network if not provided)" << std::endl;
    std::cerr << "  --neighbours N     Enable gossip mode with N neighbours (N > 0)" << std::endl;
    std::cerr << "  --targets M        Number of targets to send data (M < N, required with --neighbours)" << std::endl;
    std::cerr << "  --bitfields        Enable bitfield mode (new mode, default: disabled - old mode)" << std::endl;
    std::cerr << "  --additional-generators K  Number of additional data generators (K, default: 0)" << std::endl;
    std::cerr << "  --data-size SIZE   Data size in bytes (default: 262144 = 256 KB)" << std::endl;
    std::cerr << std::endl;
    std::cerr << "Examples:" << std::endl;
    std::cerr << "  " << program_name << " config.json                    # Simulate all nodes with erasure coding" << std::endl;
    std::cerr << "  " << program_name << " config.json 0                  # Run node 0 with erasure coding" << std::endl;
    std::cerr << "  " << program_name << " config.json --neighbours 3 --targets 2  # Gossip mode simulation" << std::endl;
    std::cerr << "  " << program_name << " config.json --data-size 65536   # Use 64 KB data size" << std::endl;
}

std::optional<CommandLineArgs> parse_arguments(int argc, char* argv[]) {
    if (argc < 2) {
        return std::nullopt;
    }
    
    CommandLineArgs args;
    args.config_path = argv[1];
    
    for (int i = 2; i < argc; ++i) {
        std::string arg = argv[i];
        
        if (arg == "--neighbours" || arg == "-n") {
            if (i + 1 >= argc) {
                std::cerr << "Error: --neighbours requires a value" << std::endl;
                return std::nullopt;
            }
            try {
                args.neighbours = std::stoull(argv[++i]);
            } catch (const std::exception&) {
                std::cerr << "Error: Invalid value for --neighbours" << std::endl;
                return std::nullopt;
            }
        } else if (arg == "--targets" || arg == "-t") {
            if (i + 1 >= argc) {
                std::cerr << "Error: --targets requires a value" << std::endl;
                return std::nullopt;
            }
            try {
                args.targets = std::stoull(argv[++i]);
            } catch (const std::exception&) {
                std::cerr << "Error: Invalid value for --targets" << std::endl;
                return std::nullopt;
            }
        } else if (arg == "--bitfields" || arg == "--use-bitfields") {
            args.use_bitfields = true;
        } else if (arg == "--additional-generators" || arg == "-k") {
            if (i + 1 >= argc) {
                std::cerr << "Error: --additional-generators requires a value" << std::endl;
                return std::nullopt;
            }
            try {
                args.additional_generators = std::stoull(argv[++i]);
            } catch (const std::exception&) {
                std::cerr << "Error: Invalid value for --additional-generators" << std::endl;
                return std::nullopt;
            }
        } else if (arg == "--data-size" || arg == "-d") {
            if (i + 1 >= argc) {
                std::cerr << "Error: --data-size requires a value" << std::endl;
                return std::nullopt;
            }
            try {
                args.data_size = std::stoull(argv[++i]);
            } catch (const std::exception&) {
                std::cerr << "Error: Invalid value for --data-size" << std::endl;
                return std::nullopt;
            }
        } else if (arg[0] != '-') {
            // Positional argument - node index
            if (!args.node_index) {
                try {
                    args.node_index = std::stoull(arg);
                } catch (const std::exception&) {
                    std::cerr << "Error: Invalid node index: " << arg << std::endl;
                    return std::nullopt;
                }
            } else {
                std::cerr << "Error: Unexpected argument: " << arg << std::endl;
                return std::nullopt;
            }
        } else {
            std::cerr << "Error: Unknown option: " << arg << std::endl;
            return std::nullopt;
        }
    }
    
    // Validation: if neighbours != 0, then targets is required
    if (args.neighbours && *args.neighbours != 0) {
        if (!args.targets) {
            std::cerr << "Error: --targets is required when --neighbours is specified" << std::endl;
            return std::nullopt;
        }
        if (*args.targets >= *args.neighbours) {
            std::cerr << "Error: --targets (" << *args.targets << ") must be less than --neighbours (" << *args.neighbours << ")" << std::endl;
            return std::nullopt;
        }
    }
    
    return args;
}

// Creates context for node with gossip configuration
InstanceContext create_context(
    const std::vector<Node>& nodes, 
    size_t index,
    const std::optional<size_t>& neighbours,
    const std::optional<size_t>& targets,
    bool use_bitfields = false,
    const std::optional<size_t>& additional_generators = std::nullopt,
    const std::optional<size_t>& data_size = std::nullopt
) {
    InstanceContext context;
    context.nodes = nodes;
    context.current_index = index;
    context.use_bitfields = use_bitfields;
    context.additional_generators = additional_generators.value_or(0);
    context.data_size = data_size.value_or(256 * 1024);  // Default: 256 KB
    
    if (neighbours && *neighbours != 0 && targets) {
        context.mode = NetworkMode::Gossip;
        context.gossip_config = GossipConfig{*neighbours, *targets};
        Logger::log("Node ", index, ": Gossip mode enabled with ", *neighbours, 
                   " neighbours and ", *targets, " targets");
    } else {
        context.mode = NetworkMode::ErasureCoding;
    }
    
    if (use_bitfields) {
        Logger::log("Node ", index, ": Bitfield mode enabled");
    } else {
        Logger::log("Node ", index, ": Old mode (without bitfields)");
    }
    
    if (context.additional_generators > 0) {
        Logger::log("Node ", index, ": Additional generators = ", context.additional_generators);
    }
    
    Logger::log("Node ", index, ": Data size = ", context.data_size, " bytes (", 
               context.data_size / 1024, " KB)");
    
    return context;
}

// Simulation mode - runs all nodes in one process
void run_simulation_mode(
    const std::vector<Node>& nodes,
    const std::optional<size_t>& neighbours = std::nullopt,
    const std::optional<size_t>& targets = std::nullopt,
    bool use_bitfields = false,
    const std::optional<size_t>& additional_generators = std::nullopt,
    const std::optional<size_t>& data_size = std::nullopt
) {
    if (neighbours && *neighbours != 0) {
        Logger::log("Starting simulation mode with ", nodes.size(), " nodes in GOSSIP mode");
        Logger::log("  Neighbours: ", *neighbours, ", Targets: ", *targets);
    } else {
        Logger::log("Starting simulation mode with ", nodes.size(), " nodes in ERASURE CODING mode");
    }
    
    // Create Instance for each node
    std::vector<std::shared_ptr<IInstance>> instances;
    instances.reserve(nodes.size());
    
    for (size_t i = 0; i < nodes.size(); ++i) {
        auto context = create_context(nodes, i, neighbours, targets, use_bitfields, additional_generators, data_size);
        
        auto result = Instance::create(context);
        
        if (result.is_ok()) {
            auto instance = result.unwrap();
            instances.push_back(instance);
        } else {
            Logger::log("Failed to create instance for node ", i, ": ", result.unwrap_err().message());
        }
    }
    
    if (instances.empty()) {
        Logger::log("No instances created, exiting");
        return;
    }
    
    // Launch all coroutines asynchronously and in parallel
    std::vector<std::future<void>> futures;
    futures.reserve(instances.size());
    
    for (size_t idx = 0; idx < instances.size(); ++idx) {
        const auto& instance = instances[idx];
        futures.push_back(std::async(std::launch::async, [instance, idx]() {
            auto task = instance->run();
            // Cast to Instance to get completion flag
            auto instance_ptr = std::dynamic_pointer_cast<Instance>(instance);
            auto completion_flag = instance_ptr ? instance_ptr->get_completion_flag() : nullptr;
            
            if (!completion_flag) {
                return;
            }
            
            // Start coroutine (it's suspended on creation)
            task.resume();
            
            // Wait for coroutine completion via atomic flag or shutdown signal
            while (!completion_flag->load(std::memory_order_acquire) && g_running.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }));
    }
    
    // Wait for shutdown signal
    Logger::log("Simulation running. Press Ctrl+C to stop.");
    
    while (g_running.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    
    Logger::log("Waiting for instances to complete...");
    
    // Small delay for completion
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    
    Logger::log("All instances completed");
}

// Single node mode - for real network operation
void run_single_node_mode(
    const std::vector<Node>& nodes, 
    size_t node_index,
    const std::optional<size_t>& neighbours = std::nullopt,
    const std::optional<size_t>& targets = std::nullopt,
    bool use_bitfields = false,
    const std::optional<size_t>& additional_generators = std::nullopt,
    const std::optional<size_t>& data_size = std::nullopt
) {
    Logger::log("Starting single node mode, index=", node_index);
    
    if (node_index >= nodes.size()) {
        Logger::log("Node index ", node_index, " is out of bounds (total nodes: ", nodes.size(), ")");
        return;
    }
    
    auto context = create_context(nodes, node_index, neighbours, targets, use_bitfields, additional_generators, data_size);
    
    auto result = Instance::create(context);
    
    if (result.is_err()) {
        Logger::log("Failed to create instance: ", result.unwrap_err().message());
        return;
    }
    
    auto instance = result.unwrap();
    
    // Start coroutine
    auto task = instance->run();
    auto completion_flag = instance->get_completion_flag();
    
    // Start coroutine (it's suspended on creation)
    task.resume();
    
    Logger::log("Node ", node_index, " running. Press Ctrl+C to stop.");
    
    // Wait for completion
    while (!completion_flag->load(std::memory_order_acquire) && g_running.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    
    Logger::log("Node ", node_index, " completed");
}

int main(int argc, char* argv[]) {
    auto args_opt = parse_arguments(argc, argv);
    if (!args_opt) {
        print_usage(argv[0]);
        return 1;
    }
    
    const auto& args = *args_opt;
    
    // Set up signal handlers
    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);
    
    try {
        // Parse JSON file
        std::vector<Node> nodes = parse_nodes_from_json(args.config_path);
        
        if (nodes.empty()) {
            Logger::log("No nodes found in config file");
            return 1;
        }
        
        Logger::log("Loaded ", nodes.size(), " nodes from config");
        
        // Validate gossip parameters relative to node count
        if (args.neighbours) {
            if (nodes.size() < 2) {
                std::cerr << "Error: gossip mode requires at least 2 nodes" << std::endl;
                return 1;
            }
            
            size_t max_neighbours = nodes.size() - 1;
            if (*args.neighbours > max_neighbours) {
                std::cerr << "Error: --neighbours (" << *args.neighbours 
                         << ") must be less than or equal to (node_count - 1) = " 
                         << max_neighbours << std::endl;
                std::cerr << "       (otherwise the node would include itself in neighbours)" << std::endl;
                return 1;
            }
        }
        
        if (args.node_index) {
            // Single node mode
            run_single_node_mode(nodes, *args.node_index, args.neighbours, args.targets, args.use_bitfields, args.additional_generators, args.data_size);
        } else {
            // Simulation mode
            run_simulation_mode(nodes, args.neighbours, args.targets, args.use_bitfields, args.additional_generators, args.data_size);
        }
        
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << std::endl;
        return 1;
    }
    
    return 0;
}
