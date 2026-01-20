#!/usr/bin/env python3
"""
Universal Shadow simulator log analyzer.
Supports modes: Erasure Coding (EC) and Gossip.
Automatically detects mode from log contents.

Usage:
    ./analyze_logs.py [OPTIONS]

Options:
    --mode {auto,ec,gossip}  Analysis mode (default: auto)
    --save FILE              Save results to file
    --limit N                Show only first N slots in examples
    --verbose                Verbose output
"""

import re
import glob
import argparse
from collections import defaultdict
from pathlib import Path


class LogAnalyzer:
    def __init__(self, mode='auto', verbose=False):
        self.mode = mode
        self.verbose = verbose
        self.slots_data = defaultdict(lambda: {
            'generate_time': None,
            'generate_node': None,
            'recoveries': {},      # for EC mode
            'verifications': {}    # for Gossip mode
        })
        
    def analyze(self):
        """Main log analysis method."""
        print("🔍 Searching for log files...")
        log_files = self._find_log_files()
        
        if not log_files:
            print("❌ Log files not found!")
            print("   Expected: shadow.data/hosts/node*/ec_udp_prototype.*.stdout")
            return None
        
        print(f"✅ Found log files: {len(log_files)}")
        
        # Detect mode if auto
        if self.mode == 'auto':
            self.mode = self._detect_mode(log_files)
            print(f"🔎 Detected mode: {self.mode.upper()}")
        
        # Parse logs
        print(f"📖 Parsing logs...")
        self._parse_logs(log_files)
        
        # Calculate statistics
        print(f"📊 Calculating statistics...")
        stats = self._calculate_stats()
        
        return stats
    
    def _find_log_files(self):
        """Finds all log files in shadow.data directory."""
        patterns = [
            "shadow.data/hosts/node*/ec_udp_prototype.*.stdout",
            "shadow.data/hosts/node*/*.stdout"
        ]
        
        files = []
        for pattern in patterns:
            files.extend(glob.glob(pattern))
        
        return sorted(set(files))
    
    def _detect_mode(self, log_files):
        """Automatically detects mode from log contents."""
        # Check first file
        if not log_files:
            return 'ec'
        
        with open(log_files[0], 'r') as f:
            content = f.read(10000)  # Read first 10KB
            
            # Search for characteristic patterns
            if 'Recovery successful' in content:
                return 'ec'
            elif 'Gossip data verified' in content:
                return 'gossip'
            else:
                # Default to EC
                return 'ec'
    
    def _parse_logs(self, log_files):
        """Parses log files and fills slots_data."""
        for log_file in log_files:
            # Extract node number from path
            match = re.search(r'node(\d+)', log_file)
            if not match:
                continue
            
            node_idx = int(match.group(1))
            
            try:
                with open(log_file, 'r') as f:
                    for line in f:
                        self._parse_line(line, node_idx)
            except Exception as e:
                if self.verbose:
                    print(f"⚠️  Error reading {log_file}: {e}")
    
    def _parse_line(self, line, node_idx):
        """Parses one log line."""
        # Data generation (common for both modes)
        match = re.search(r'\[(\d+)\.(\d+)s\].*Generating data for slot (\d+)', line)
        if match:
            seconds = int(match.group(1))
            millis = int(match.group(2))
            slot = int(match.group(3))
            timestamp_ms = seconds * 1000 + millis
            
            self.slots_data[slot]['generate_time'] = timestamp_ms
            self.slots_data[slot]['generate_node'] = node_idx
            return
        
        if self.mode == 'ec':
            # Data recovery (EC mode)
            match = re.search(r'\[(\d+)\.(\d+)s\].*Recovery successful for slot (\d+)', line)
            if match:
                seconds = int(match.group(1))
                millis = int(match.group(2))
                slot = int(match.group(3))
                timestamp_ms = seconds * 1000 + millis
                
                self.slots_data[slot]['recoveries'][node_idx] = timestamp_ms
                return
        
        elif self.mode == 'gossip':
            # Data verification (Gossip mode)
            match = re.search(r'\[(\d+)\.(\d+)s\].*Gossip data verified successfully for slot (\d+)', line)
            if match:
                seconds = int(match.group(1))
                millis = int(match.group(2))
                slot = int(match.group(3))
                timestamp_ms = seconds * 1000 + millis
                
                self.slots_data[slot]['verifications'][node_idx] = timestamp_ms
                return
    
    def _calculate_stats(self):
        """Calculates per-slot statistics."""
        valid_slots = []
        latencies = []
        
        for slot in sorted(self.slots_data.keys()):
            data = self.slots_data[slot]
            
            if data['generate_time'] is None:
                continue
            
            # Select data source depending on mode
            if self.mode == 'ec':
                events = data['recoveries']
            else:  # gossip
                events = data['verifications']
            
            if not events:
                continue
            
            # Find maximum time (when last node received data)
            max_event_time = max(events.values())
            
            # Calculate latency
            latency_ms = max_event_time - data['generate_time']
            
            valid_slots.append({
                'slot': slot,
                'generate_time': data['generate_time'],
                'max_event_time': max_event_time,
                'latency_ms': latency_ms,
                'event_count': len(events),
                'generate_node': data['generate_node']
            })
            
            latencies.append(latency_ms)
        
        if not latencies:
            return None
        
        return {
            'mode': self.mode,
            'valid_slots': valid_slots,
            'total_slots': len(valid_slots),
            'avg_latency': sum(latencies) / len(latencies),
            'min_latency': min(latencies),
            'max_latency': max(latencies),
            'latencies': latencies
        }
    
    def print_stats(self, stats, limit=10):
        """Prints statistics in a nice format."""
        if not stats:
            print("\n❌ No data for analysis!")
            return
        
        mode_name = "Erasure Coding" if stats['mode'] == 'ec' else "Gossip"
        event_name = "recoveries" if stats['mode'] == 'ec' else "verifications"
        
        print("\n" + "="*70)
        print(f"  📊 ANALYSIS RESULTS: {mode_name}")
        print("="*70)
        print(f"Slots with data:  {stats['total_slots']}")
        print(f"Average time:     {stats['avg_latency']:.2f} ms")
        print(f"Minimum time: {stats['min_latency']} ms")
        print(f"Maximum time: {stats['max_latency']} ms")
        
        total_events = sum(s['event_count'] for s in stats['valid_slots'])
        print(f"Total {event_name}: {total_events}")
        print("="*70)
        
        # Show first N slots
        if limit > 0:
            print(f"\n🔍 First {min(limit, len(stats['valid_slots']))} slots:")
            for s in stats['valid_slots'][:limit]:
                print(f"  Slot {s['slot']}: {s['latency_ms']} ms "
                      f"({s['event_count']} nodes, generator: node{s['generate_node']})")
        
        print()
    
    def save_stats(self, stats, filename, limit=None):
        """Saves statistics to file."""
        if not stats:
            print("❌ No data to save!")
            return
        
        mode_name = "Erasure Coding" if stats['mode'] == 'ec' else "Gossip"
        event_name = "recoveries" if stats['mode'] == 'ec' else "verifications"
        
        # Determine which slots to output
        slots_to_save = stats['valid_slots'] if limit is None or limit <= 0 else stats['valid_slots'][:limit]
        
        with open(filename, 'w', encoding='utf-8') as f:
            f.write(f"{mode_name.upper()} MODE ANALYSIS\n")
            f.write("="*70 + "\n")
            f.write(f"Valid slots: {stats['total_slots']}\n")
            f.write(f"Average latency: {stats['avg_latency']:.2f} ms\n")
            f.write(f"Min latency: {stats['min_latency']} ms\n")
            f.write(f"Max latency: {stats['max_latency']} ms\n")
            f.write(f"\nPer-slot details")
            if limit and limit > 0:
                f.write(f" (first {min(limit, len(stats['valid_slots']))} slots)")
            f.write(f":\n")
            f.write("-"*70 + "\n")
            
            for s in slots_to_save:
                f.write(f"Slot {s['slot']:>12}: {s['latency_ms']:>6} ms | "
                       f"{s['event_count']:>3} nodes | "
                       f"generator: node{s['generate_node']}\n")
        
        print(f"✅ Results saved to {filename}")


def main():
    parser = argparse.ArgumentParser(
        description='Universal Shadow simulator log analyzer',
        formatter_class=argparse.RawDescriptionHelpFormatter
    )
    
    parser.add_argument('--mode', 
                       choices=['auto', 'ec', 'gossip'],
                       default='auto',
                       help='Analysis mode (default: auto)')
    
    parser.add_argument('--save',
                       metavar='FILE',
                       help='Save results to file')
    
    parser.add_argument('--limit',
                       type=int,
                       default=10,
                       metavar='N',
                       help='Show first N slots in examples (default: 10)')
    
    parser.add_argument('--verbose', '-v',
                       action='store_true',
                       help='Verbose output')
    
    args = parser.parse_args()
    
    # Check if log directory exists
    if not Path("shadow.data").exists():
        print("❌ shadow.data directory not found!")
        print("   Run simulation through Shadow first.")
        return 1
    
    # Analyze
    analyzer = LogAnalyzer(mode=args.mode, verbose=args.verbose)
    stats = analyzer.analyze()
    
    if not stats:
        return 1
    
    # Print statistics
    analyzer.print_stats(stats, limit=args.limit)
    
    # Save if needed
    if args.save:
        analyzer.save_stats(stats, args.save, limit=args.limit)
    
    return 0


if __name__ == '__main__':
    exit(main())
