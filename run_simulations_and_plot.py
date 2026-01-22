#!/usr/bin/env python3
"""
Скрипт для запуска симуляций и построения графиков зависимости процента 
восстановивших данные узлов от времени.

Скрипт автоматически:
1. Для каждой конфигурации изменяет config.hpp (размер данных, размер чанка)
2. Перекомпилирует приложение
3. Генерирует конфигурацию shadow
4. Запускает симуляцию на 100 слотов
5. Анализирует логи и извлекает данные о проценте восстановивших узлов
6. Строит 3 графика согласно требованиям

Требования:
- Установлен Python 3
- Установлен matplotlib: pip install matplotlib
- Скомпилировано приложение: cd build && cmake .. && make
- Установлен shadow симулятор
- Файл atlas_v201801.shadow_v2.gml должен существовать

Использование:
    ./run_simulations_and_plot.py

Результат:
    Графики сохраняются в файлы graph_1.png, graph_2.png, graph_3.png
"""

import os
import sys
import subprocess
import re
import json
import shutil
from pathlib import Path
from collections import defaultdict
from typing import Dict, List, Tuple, Optional

try:
    import matplotlib.pyplot as plt
except ImportError:
    print("❌ Ошибка: matplotlib не установлен")
    print("   Установите: pip install matplotlib")
    sys.exit(1)

# Цвета для графиков
COLORS = {
    'gossip_200_50_8': 'red',
    'gossip_200_10_5': 'blue',
    'ec_200': 'orange',
    'ec_200_1200': 'orange',
    'ec_200_4kb': 'red',
    'ec_200_8kb': 'blue',
}

# Конфигурации для симуляций
CONFIGURATIONS = [
    # График 1: 60 Кб, chunk 1200 байт, atlas
    {
        'name': 'gossip_200_50_8_60kb',
        'data_size_kb': 60,
        'chunk_size': 1200,
        'nodes': 200,
        'mode': 'gossip',
        'neighbours': 50,
        'targets': 8,
        'topology': 'atlas',
        'graph_num': 1,
        'color': 'red',
        'label': 'Gossip 200 узлов neighbours=50 targets=8'
    },
    {
        'name': 'gossip_200_10_5_60kb',
        'data_size_kb': 60,
        'chunk_size': 1200,
        'nodes': 200,
        'mode': 'gossip',
        'neighbours': 10,
        'targets': 5,
        'topology': 'atlas',
        'graph_num': 1,
        'color': 'blue',
        'label': 'Gossip 200 узлов neighbours=10 targets=5'
    },
    {
        'name': 'ec_200_60kb',
        'data_size_kb': 60,
        'chunk_size': 1200,
        'nodes': 200,
        'mode': 'ec',
        'topology': 'atlas',
        'graph_num': 1,
        'color': 'orange',
        'label': 'Erasure Coding 200 узлов'
    },
    # График 2: 16 Кб, chunk 1200 байт, atlas
    {
        'name': 'gossip_200_50_8_16kb',
        'data_size_kb': 16,
        'chunk_size': 1200,
        'nodes': 200,
        'mode': 'gossip',
        'neighbours': 50,
        'targets': 8,
        'topology': 'atlas',
        'graph_num': 2,
        'color': 'red',
        'label': 'Gossip 200 узлов neighbours=50 targets=8'
    },
    {
        'name': 'gossip_200_10_5_16kb',
        'data_size_kb': 16,
        'chunk_size': 1200,
        'nodes': 200,
        'mode': 'gossip',
        'neighbours': 10,
        'targets': 5,
        'topology': 'atlas',
        'graph_num': 2,
        'color': 'blue',
        'label': 'Gossip 200 узлов neighbours=10 targets=5'
    },
    {
        'name': 'ec_200_16kb',
        'data_size_kb': 16,
        'chunk_size': 1200,
        'nodes': 200,
        'mode': 'ec',
        'topology': 'atlas',
        'graph_num': 2,
        'color': 'orange',
        'label': 'Erasure Coding 200 узлов'
    },
    # График 3: 256 Кб, разные размеры чанков, atlas
    {
        'name': 'ec_200_256kb_1200',
        'data_size_kb': 256,
        'chunk_size': 1200,
        'nodes': 200,
        'mode': 'ec',
        'topology': 'atlas',
        'graph_num': 3,
        'color': 'orange',
        'label': 'EC 200 узлов chunk=1200 байт'
    },
    {
        'name': 'ec_200_256kb_4kb',
        'data_size_kb': 256,
        'chunk_size': 4096,
        'nodes': 200,
        'mode': 'ec',
        'topology': 'atlas',
        'graph_num': 3,
        'color': 'red',
        'label': 'EC 200 узлов chunk=4 Кб'
    },
    {
        'name': 'ec_200_256kb_8kb',
        'data_size_kb': 256,
        'chunk_size': 8192,
        'nodes': 200,
        'mode': 'ec',
        'topology': 'atlas',
        'graph_num': 3,
        'color': 'blue',
        'label': 'EC 200 узлов chunk=8 Кб'
    },
]

SCRIPT_DIR = Path(__file__).parent.absolute()
BUILD_DIR = SCRIPT_DIR / "build"
CONFIG_HPP = SCRIPT_DIR / "config.hpp"
ATLAS_PATH = SCRIPT_DIR / "atlas_v201801.shadow_v2.gml"
SLOTS = 100
SIMULATION_TIME = f"{SLOTS + 10}s"  # 100 слотов + запас


def backup_config():
    """Создает резервную копию config.hpp"""
    backup_path = CONFIG_HPP.with_suffix('.hpp.backup')
    if not backup_path.exists():
        shutil.copy2(CONFIG_HPP, backup_path)
        print(f"✅ Создана резервная копия: {backup_path}")
    return backup_path


def restore_config(backup_path):
    """Восстанавливает config.hpp из резервной копии"""
    if backup_path.exists():
        shutil.copy2(backup_path, CONFIG_HPP)
        print(f"✅ Восстановлен config.hpp из резервной копии")


def update_config(data_size_kb: int, chunk_size: int):
    """Обновляет config.hpp с новыми параметрами"""
    with open(CONFIG_HPP, 'r') as f:
        content = f.read()
    
    # Обновляем kDataSize
    data_size_bytes = data_size_kb * 1024
    content = re.sub(
        r'static constexpr size_t kDataSize = \d+ \* 1024;',
        f'static constexpr size_t kDataSize = {data_size_bytes};',
        content
    )
    
    # Обновляем kChunkSize
    content = re.sub(
        r'static constexpr size_t kChunkSize = \d+;',
        f'static constexpr size_t kChunkSize = {chunk_size};',
        content
    )
    
    with open(CONFIG_HPP, 'w') as f:
        f.write(content)
    
    print(f"  📝 Обновлен config.hpp: data_size={data_size_kb}KB, chunk_size={chunk_size} байт")


def rebuild():
    """Перекомпилирует приложение"""
    print("  🔨 Компиляция...")
    result = subprocess.run(
        ['make', '-C', str(BUILD_DIR), '-j4'],
        capture_output=True,
        text=True
    )
    if result.returncode != 0:
        print(f"  ❌ Ошибка компиляции:")
        print(result.stderr)
        return False
    print("  ✅ Компиляция завершена")
    return True


def generate_shadow_config(config: Dict) -> Path:
    """Генерирует конфигурацию shadow"""
    print(f"  📋 Генерация конфигурации shadow...")
    
    cmd = [
        str(SCRIPT_DIR / "generate_shadow_config.sh"),
        '--nodes', str(config['nodes']),
        '--time', SIMULATION_TIME,
        '--mode', config['mode'],
        '--topology', config['topology'],
        '--atlas-path', str(ATLAS_PATH)
    ]
    
    if config['mode'] == 'gossip':
        cmd.extend(['--neighbours', str(config['neighbours'])])
        cmd.extend(['--targets', str(config['targets'])])
    
    result = subprocess.run(cmd, capture_output=True, text=True, cwd=str(SCRIPT_DIR))
    if result.returncode != 0:
        print(f"  ❌ Ошибка генерации конфигурации:")
        print(result.stderr)
        return None
    
    # Определяем имя файла конфигурации
    yaml_name = f"shadow_{config['nodes']}_{config['mode']}"
    if config['topology'] == 'atlas':
        yaml_name += "_atlas"
    yaml_name += ".yaml"
    
    yaml_path = SCRIPT_DIR / yaml_name
    print(f"  ✅ Конфигурация создана: {yaml_path}")
    return yaml_path


def run_simulation(yaml_path: Path, config_name: str) -> bool:
    """Запускает симуляцию shadow"""
    print(f"  🚀 Запуск симуляции...")
    
    # Очищаем предыдущие результаты
    shadow_data_dir = SCRIPT_DIR / "shadow.data"
    if shadow_data_dir.exists():
        shutil.rmtree(shadow_data_dir)
    
    log_file = yaml_path.with_suffix('.log')
    
    with open(log_file, 'w') as log:
        result = subprocess.run(
            ['shadow', str(yaml_path)],
            cwd=str(SCRIPT_DIR),
            stdout=log,
            stderr=subprocess.STDOUT
        )
    
    if result.returncode != 0:
        print(f"  ❌ Ошибка симуляции. См. {log_file}")
        return False
    
    # Сохраняем shadow.data для этой конфигурации
    saved_data_dir = SCRIPT_DIR / f"shadow.data.{config_name}"
    if shadow_data_dir.exists():
        if saved_data_dir.exists():
            shutil.rmtree(saved_data_dir)
        shutil.copytree(shadow_data_dir, saved_data_dir)
        print(f"  💾 Логи сохранены в shadow.data.{config_name}")
    
    print(f"  ✅ Симуляция завершена")
    return True


def analyze_logs_for_recovery_percentage(config: Dict, use_saved_data: bool = False) -> Optional[List[Tuple[float, float]]]:
    """
    Анализирует логи и возвращает список (время_мс, процент_восстановивших)
    для каждого слота
    
    Args:
        config: Конфигурация симуляции
        use_saved_data: Если True, использует сохраненные логи из shadow.data.{config_name}
    """
    print(f"  📊 Анализ логов...")
    
    # Определяем директорию с логами
    if use_saved_data:
        log_dir = SCRIPT_DIR / f"shadow.data.{config['name']}"
    else:
        log_dir = SCRIPT_DIR / "shadow.data"
    
    log_files = list((log_dir / "hosts").glob("node*/ec_udp_prototype.*.stdout"))
    if not log_files:
        print(f"  ❌ Логи не найдены в {log_dir}")
        return None
    
    # Парсим логи
    slots_data = defaultdict(lambda: {
        'generate_time': None,
        'generate_node': None,
        'recoveries': {},  # node_idx -> timestamp_ms
        'verifications': {}  # node_idx -> timestamp_ms (для gossip)
    })
    
    mode = config['mode']
    node_count = config['nodes']
    
    for log_file in log_files:
        # Извлекаем номер узла
        match = re.search(r'node(\d+)', str(log_file))
        if not match:
            continue
        
        node_idx = int(match.group(1))
        
        try:
            with open(log_file, 'r') as f:
                for line in f:
                    # Генерация данных
                    # Формат: [946684802.040s] Node X: Generating data for slot Y
                    match = re.search(r'\[(\d+)\.(\d+)s\].*Generating data for slot (\d+)', line)
                    if match:
                        seconds = int(match.group(1))
                        millis_part = match.group(2)
                        # Преобразуем дробную часть в миллисекунды (первые 3 цифры)
                        millis = int(millis_part[:3].ljust(3, '0')) if len(millis_part) >= 3 else 0
                        slot = int(match.group(3))
                        timestamp_ms = seconds * 1000 + millis
                        slots_data[slot]['generate_time'] = timestamp_ms
                        slots_data[slot]['generate_node'] = node_idx
                        continue
                    
                    # Восстановление (EC mode)
                    # Формат: [946684802.040s] Node X: Recovery successful for slot Y
                    if mode == 'ec':
                        match = re.search(r'\[(\d+)\.(\d+)s\].*Recovery successful for slot (\d+)', line)
                        if match:
                            seconds = int(match.group(1))
                            millis_part = match.group(2)
                            millis = int(millis_part[:3].ljust(3, '0')) if len(millis_part) >= 3 else 0
                            slot = int(match.group(3))
                            timestamp_ms = seconds * 1000 + millis
                            slots_data[slot]['recoveries'][node_idx] = timestamp_ms
                    
                    # Верификация (Gossip mode)
                    # Формат: [946684802.040s] Node X: Gossip data verified successfully for slot Y
                    elif mode == 'gossip':
                        match = re.search(r'\[(\d+)\.(\d+)s\].*Gossip data verified successfully for slot (\d+)', line)
                        if match:
                            seconds = int(match.group(1))
                            millis_part = match.group(2)
                            millis = int(millis_part[:3].ljust(3, '0')) if len(millis_part) >= 3 else 0
                            slot = int(match.group(3))
                            timestamp_ms = seconds * 1000 + millis
                            slots_data[slot]['verifications'][node_idx] = timestamp_ms
        except Exception as e:
            print(f"  ⚠️  Ошибка чтения {log_file}: {e}")
            continue
    
    # Находим минимальный слот для нормализации
    if not slots_data:
        print(f"  ❌ Нет данных о слотах")
        return None
    
    min_slot = min(slots_data.keys())
    print(f"  📍 Минимальный слот: {min_slot}, обрабатываем слоты 0-{SLOTS-1}")
    
    # Обрабатываем данные для каждого слота (относительные слоты 0-99)
    all_data_points = []
    processed_slots = 0
    
    for abs_slot in sorted(slots_data.keys()):
        # Вычисляем относительный слот
        rel_slot = abs_slot - min_slot
        
        if rel_slot >= SLOTS or rel_slot < 0:
            continue
        
        data = slots_data[abs_slot]
        if data['generate_time'] is None:
            continue
        
        # Выбираем события в зависимости от режима
        if mode == 'ec':
            events = data['recoveries']
        else:
            events = data['verifications']
        
        if not events:
            continue
        
        generate_time = data['generate_time']
        
        # Создаем временную шкалу событий
        # Группируем события по времени (на случай одинаковых временных меток)
        event_times_dict = defaultdict(list)
        for node_idx, event_time in events.items():
            event_times_dict[event_time].append(node_idx)
        
        # Сортируем по времени и считаем накопленное количество восстановивших узлов
        sorted_times = sorted(event_times_dict.keys())
        current_recovered = 0
        
        for event_time in sorted_times:
            # Количество узлов, восстановивших в этот момент
            nodes_at_this_time = len(event_times_dict[event_time])
            current_recovered += nodes_at_this_time
            time_from_generation = event_time - generate_time
            percentage = (current_recovered / node_count) * 100
            all_data_points.append((time_from_generation, percentage))
        
        processed_slots += 1
    
    if not all_data_points:
        print(f"  ❌ Нет данных для анализа")
        return None
    
    print(f"  ✅ Обработано {processed_slots} слотов, найдено {len(all_data_points)} точек данных")
    return all_data_points


def plot_graph(graph_num: int, configs: List[Dict], all_data: Dict[str, List[Tuple[float, float]]]):
    """Строит график для указанного номера"""
    plt.figure(figsize=(12, 8))
    
    for config in configs:
        if config['graph_num'] != graph_num:
            continue
        
        name = config['name']
        if name not in all_data or not all_data[name]:
            print(f"  ⚠️  Нет данных для {name}")
            continue
        
        data_points = all_data[name]
        
        if not data_points:
            continue
        
        # Сортируем по времени
        sorted_data = sorted(data_points)
        times = [t for t, _ in sorted_data]
        percentages = [p for _, p in sorted_data]
        
        # Агрегируем данные: для каждого временного интервала берем максимальный процент
        # Это дает монотонно возрастающую кривую
        if len(times) > 0:
            max_time = max(times)
            # Создаем интервалы по 5 мс для более детального графика
            interval_size = 5.0
            num_intervals = int(max_time / interval_size) + 1
            
            # Словарь для хранения максимального процента в каждом интервале
            interval_data = {}
            
            for t, p in zip(times, percentages):
                interval_idx = int(t / interval_size)
                if interval_idx not in interval_data:
                    interval_data[interval_idx] = p
                else:
                    interval_data[interval_idx] = max(interval_data[interval_idx], p)
            
            # Строим монотонно возрастающую кривую
            aggregated_times = []
            aggregated_percentages = []
            current_max_pct = 0.0
            
            for i in range(num_intervals):
                interval_time = i * interval_size
                interval_pct = interval_data.get(i, current_max_pct)
                
                # Обновляем максимум (кривая не может убывать)
                if interval_pct > current_max_pct:
                    current_max_pct = interval_pct
                    aggregated_times.append(interval_time)
                    aggregated_percentages.append(current_max_pct)
            
            # Добавляем последнюю точку, если нужно
            if aggregated_times and aggregated_times[-1] < max_time:
                final_pct = max(percentages)
                if final_pct > current_max_pct:
                    aggregated_times.append(max_time)
                    aggregated_percentages.append(final_pct)
            
            # Если данных мало, используем исходные точки с монотонизацией
            if len(aggregated_times) < 5:
                aggregated_times = []
                aggregated_percentages = []
                current_max = 0.0
                for t, p in sorted_data:
                    if p > current_max:
                        current_max = p
                        aggregated_times.append(t)
                        aggregated_percentages.append(p)
            
            plt.plot(aggregated_times, aggregated_percentages, 
                    color=config['color'], 
                    label=config['label'],
                    linewidth=2,
                    marker='o' if len(aggregated_times) < 50 else None,
                    markersize=3)
    
    plt.xlabel('Время от генерации данных (мс)', fontsize=12)
    plt.ylabel('Процент восстановивших данные узлов (%)', fontsize=12)
    
    if graph_num == 1:
        plt.title('Зависимость процента восстановивших данные узлов от времени\n'
                  'Размер данных: 60 Кб, размер чанка: 1200 байт, режим atlas', fontsize=14)
    elif graph_num == 2:
        plt.title('Зависимость процента восстановивших данные узлов от времени\n'
                  'Размер данных: 16 Кб, размер чанка: 1200 байт, режим atlas', fontsize=14)
    elif graph_num == 3:
        plt.title('Зависимость процента восстановивших данные узлов от времени\n'
                  'Размер данных: 256 Кб, режим atlas', fontsize=14)
    
    plt.grid(True, alpha=0.3)
    plt.legend(fontsize=10)
    
    # Устанавливаем диапазон по оси X
    if graph_num == 3:
        # Для графика 3 устанавливаем диапазон 25-55 мс для лучшей видимости всех графиков
        plt.xlim(25, 55)
    else:
        plt.xlim(left=0)
    
    plt.ylim(0, 105)
    
    output_file = SCRIPT_DIR / f"graph_{graph_num}.png"
    plt.savefig(output_file, dpi=300, bbox_inches='tight')
    print(f"  ✅ График сохранен: {output_file}")
    plt.close()


def main():
    print("=" * 70)
    print("  ЗАПУСК СИМУЛЯЦИЙ И ПОСТРОЕНИЕ ГРАФИКОВ")
    print("=" * 70)
    print()
    
    # Проверяем наличие необходимых файлов
    if not CONFIG_HPP.exists():
        print(f"❌ Файл {CONFIG_HPP} не найден")
        return 1
    
    if not ATLAS_PATH.exists():
        print(f"❌ Файл {ATLAS_PATH} не найден")
        return 1
    
    if not BUILD_DIR.exists():
        print(f"❌ Директория {BUILD_DIR} не найдена")
        print(f"   Запустите: mkdir -p build && cd build && cmake .. && make")
        return 1
    
    executable = BUILD_DIR / "ec_udp_prototype"
    if not executable.exists():
        print(f"❌ Исполняемый файл {executable} не найден")
        print(f"   Запустите: cd build && make")
        return 1
    
    # Создаем резервную копию config.hpp
    backup_path = backup_config()
    
    try:
        # Запускаем симуляции для каждой конфигурации
        all_data = {}
        
        for i, config in enumerate(CONFIGURATIONS, 1):
            print()
            print("=" * 70)
            print(f"  Конфигурация {i}/{len(CONFIGURATIONS)}: {config['name']}")
            print("=" * 70)
            
            # Обновляем config.hpp
            update_config(config['data_size_kb'], config['chunk_size'])
            
            # Перекомпилируем
            if not rebuild():
                print(f"  ❌ Пропуск конфигурации {config['name']} из-за ошибки компиляции")
                continue
            
            # Генерируем конфигурацию shadow
            yaml_path = generate_shadow_config(config)
            if not yaml_path:
                print(f"  ❌ Пропуск конфигурации {config['name']} из-за ошибки генерации")
                continue
            
            # Запускаем симуляцию
            if not run_simulation(yaml_path, config['name']):
                print(f"  ❌ Пропуск конфигурации {config['name']} из-за ошибки симуляции")
                continue
            
            # Анализируем логи (используем текущие логи из shadow.data)
            data_points = analyze_logs_for_recovery_percentage(config, use_saved_data=False)
            if data_points:
                all_data[config['name']] = data_points
        
        # Строим графики
        print()
        print("=" * 70)
        print("  ПОСТРОЕНИЕ ГРАФИКОВ")
        print("=" * 70)
        
        for graph_num in [1, 2, 3]:
            print(f"\n📈 График {graph_num}...")
            plot_graph(graph_num, CONFIGURATIONS, all_data)
        
        print()
        print("=" * 70)
        print("  ✅ ВСЕ ЗАДАЧИ ВЫПОЛНЕНЫ")
        print("=" * 70)
        
    finally:
        # Восстанавливаем config.hpp
        restore_config(backup_path)
    
    return 0


if __name__ == '__main__':
    sys.exit(main())
