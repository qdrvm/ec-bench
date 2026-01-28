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
    'gossip_500_50_8': 'red',
    'gossip_500_10_5': 'blue',
    'ec_500': 'orange',
    'ec_200_1200': 'orange',
    'ec_200_4kb': 'red',
    'ec_200_8kb': 'blue',
}

# Конфигурации для симуляций
CONFIGURATIONS = [
    # График 1: 60 Кб, chunk 1200 байт, atlas
    {
        'name': 'gossip_500_50_8_60kb',
        'data_size_kb': 60,
        'chunk_size': 1200,
        'nodes': 500,
        'mode': 'gossip',
        'neighbours': 50,
        'targets': 8,
        'topology': 'atlas',
        'graph_num': 1,
        'color': 'red',
        'label': 'Gossip 500 узлов neighbours=50 targets=8'
    },
    {
        'name': 'gossip_500_10_5_60kb',
        'data_size_kb': 60,
        'chunk_size': 1200,
        'nodes': 500,
        'mode': 'gossip',
        'neighbours': 10,
        'targets': 5,
        'topology': 'atlas',
        'graph_num': 1,
        'color': 'blue',
        'label': 'Gossip 500 узлов neighbours=10 targets=5'
    },
    {
        'name': 'ec_500_60kb',
        'data_size_kb': 60,
        'chunk_size': 1200,
        'nodes': 500,
        'mode': 'ec',
        'topology': 'atlas',
        'graph_num': 1,
        'color': 'orange',
        'label': 'Erasure Coding 500 узлов'
    },
    # График 2: 16 Кб, chunk 1200 байт, atlas
    {
        'name': 'gossip_500_50_8_16kb',
        'data_size_kb': 16,
        'chunk_size': 1200,
        'nodes': 500,
        'mode': 'gossip',
        'neighbours': 50,
        'targets': 8,
        'topology': 'atlas',
        'graph_num': 2,
        'color': 'red',
        'label': 'Gossip 500 узлов neighbours=50 targets=8'
    },
    {
        'name': 'gossip_500_10_5_16kb',
        'data_size_kb': 16,
        'chunk_size': 1200,
        'nodes': 500,
        'mode': 'gossip',
        'neighbours': 10,
        'targets': 5,
        'topology': 'atlas',
        'graph_num': 2,
        'color': 'blue',
        'label': 'Gossip 500 узлов neighbours=10 targets=5'
    },
    {
        'name': 'ec_500_16kb',
        'data_size_kb': 16,
        'chunk_size': 1200,
        'nodes': 500,
        'mode': 'ec',
        'topology': 'atlas',
        'graph_num': 2,
        'color': 'orange',
        'label': 'Erasure Coding 500 узлов'
    },
    # График 3: 256 Кб, разные размеры чанков, atlas
    # Теперь chunk_size влияет на размер шардов через подбор оптимального количества валидаторов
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
    # График 4: 256 Кб, chunk 1200 байт, разные количества узлов, atlas
    {
        'name': 'ec_50_256kb_1200',
        'data_size_kb': 256,
        'chunk_size': 1200,
        'nodes': 50,
        'mode': 'ec',
        'topology': 'atlas',
        'graph_num': 4,
        'color': 'orange',
        'label': 'EC 50 узлов'
    },
    {
        'name': 'ec_100_256kb_1200',
        'data_size_kb': 256,
        'chunk_size': 1200,
        'nodes': 100,
        'mode': 'ec',
        'topology': 'atlas',
        'graph_num': 4,
        'color': 'blue',
        'label': 'EC 100 узлов'
    },
    {
        'name': 'ec_200_256kb_1200_graph4',
        'data_size_kb': 256,
        'chunk_size': 1200,
        'nodes': 200,
        'mode': 'ec',
        'topology': 'atlas',
        'graph_num': 4,
        'color': 'red',
        'label': 'EC 200 узлов'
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
    
    # Проверяем текущие значения перед обновлением
    data_size_match = re.search(r'static constexpr size_t kDataSize = (\d+)(?:\s*\*\s*1024)?;', content)
    chunk_size_match = re.search(r'static constexpr size_t kChunkSize = (\d+);', content)
    
    if data_size_match:
        current_data_size = int(data_size_match.group(1))
        if '*' in data_size_match.group(0):
            current_data_size *= 1024
    else:
        current_data_size = None
    
    if chunk_size_match:
        current_chunk_size = int(chunk_size_match.group(1))
    else:
        current_chunk_size = None
    
    # Обновляем kDataSize
    # Поддерживаем оба формата: "число * 1024" и просто "число"
    data_size_bytes = data_size_kb * 1024
    # Ищем строку с kDataSize и заменяем значение независимо от формата
    new_content = re.sub(
        r'(static constexpr size_t kDataSize = )\d+(?:\s*\*\s*1024)?(;)',
        r'\g<1>' + str(data_size_bytes) + r'\g<2>',
        content
    )
    
    # Проверяем, что замена произошла
    if new_content == content:
        print(f"  ⚠️  Предупреждение: kDataSize не был обновлен!")
    
    # Обновляем kChunkSize
    new_content = re.sub(
        r'(static constexpr size_t kChunkSize = )\d+(;)',
        r'\g<1>' + str(chunk_size) + r'\g<2>',
        new_content
    )
    
    # Проверяем, что замена произошла
    if new_content == content:
        print(f"  ⚠️  Предупреждение: kChunkSize не был обновлен!")
    
    # Проверяем, что значения действительно обновились
    verify_data_size_match = re.search(r'static constexpr size_t kDataSize = (\d+)(?:\s*\*\s*1024)?;', new_content)
    verify_chunk_size_match = re.search(r'static constexpr size_t kChunkSize = (\d+);', new_content)
    
    if verify_data_size_match:
        verify_data_size = int(verify_data_size_match.group(1))
        if '*' in verify_data_size_match.group(0):
            verify_data_size *= 1024
        if verify_data_size != data_size_bytes:
            print(f"  ⚠️  Ошибка: kDataSize не обновился правильно! Ожидалось {data_size_bytes}, получено {verify_data_size}")
    
    if verify_chunk_size_match:
        verify_chunk_size = int(verify_chunk_size_match.group(1))
        if verify_chunk_size != chunk_size:
            print(f"  ⚠️  Ошибка: kChunkSize не обновился правильно! Ожидалось {chunk_size}, получено {verify_chunk_size}")
    
    with open(CONFIG_HPP, 'w') as f:
        f.write(new_content)
    
    print(f"  📝 Обновлен config.hpp: data_size={data_size_kb}KB ({data_size_bytes} байт), chunk_size={chunk_size} байт")
    if current_data_size is not None and current_chunk_size is not None:
        if current_data_size != data_size_bytes or current_chunk_size != chunk_size:
            print(f"     (было: data_size={current_data_size} байт, chunk_size={current_chunk_size} байт)")


def rebuild():
    """Перекомпилирует приложение"""
    print("  🔨 Компиляция...")
    
    # Проверяем время модификации бинарника до компиляции
    executable = BUILD_DIR / "ec_udp_prototype"
    mtime_before = executable.stat().st_mtime if executable.exists() else 0
    
    result = subprocess.run(
        ['make', '-C', str(BUILD_DIR), '-j4'],
        capture_output=True,
        text=True
    )
    if result.returncode != 0:
        print(f"  ❌ Ошибка компиляции:")
        print(result.stderr)
        return False
    
    # Проверяем, что бинарник действительно обновился
    if executable.exists():
        mtime_after = executable.stat().st_mtime
        if mtime_after <= mtime_before:
            print(f"  ⚠️  Предупреждение: бинарник не обновился после компиляции!")
        else:
            print(f"  ✅ Компиляция завершена (бинарник обновлен)")
    else:
        print(f"  ⚠️  Предупреждение: бинарник не найден после компиляции!")
    
    return True


def generate_shadow_config(config: Dict, use_bitfields: bool = False, additional_generators: Optional[int] = None) -> Path:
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
    elif config['mode'] == 'ec' and use_bitfields:
        cmd.append('--bitfields')
    
    # Add additional-generators if specified
    if additional_generators is not None:
        cmd.extend(['--additional-generators', str(additional_generators)])
    
    result = subprocess.run(cmd, capture_output=True, text=True, cwd=str(SCRIPT_DIR))
    if result.returncode != 0:
        print(f"  ❌ Ошибка генерации конфигурации:")
        print(result.stderr)
        return None
    
    # Скрипт генерирует файл с определенным именем, определяем его
    default_yaml_name = f"shadow_{config['nodes']}_{config['mode']}"
    if config['topology'] == 'atlas':
        default_yaml_name += "_atlas"
    default_yaml_name += ".yaml"
    
    default_yaml_path = SCRIPT_DIR / default_yaml_name
    
    # Переименовываем файл, добавляя размер данных и чанка для уникальности
    yaml_name = f"shadow_{config['nodes']}_{config['mode']}"
    if config['topology'] == 'atlas':
        yaml_name += "_atlas"
    # Добавляем размер данных и чанка для уникальности конфигурации
    yaml_name += f"_{config['data_size_kb']}kb_chunk{config['chunk_size']}"
    yaml_name += ".yaml"
    
    yaml_path = SCRIPT_DIR / yaml_name
    
    # Переименовываем файл, если он существует
    if default_yaml_path.exists():
        if yaml_path.exists():
            yaml_path.unlink()  # Удаляем старый файл, если существует
        default_yaml_path.rename(yaml_path)
        print(f"  ✅ Конфигурация создана: {yaml_path}")
    else:
        print(f"  ⚠️  Файл {default_yaml_path} не найден после генерации")
        return None
    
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
        if not log_dir.exists():
            print(f"  ⚠️  Сохраненная директория {log_dir} не найдена, пробуем текущую...")
            log_dir = SCRIPT_DIR / "shadow.data"
    else:
        log_dir = SCRIPT_DIR / "shadow.data"
    
    if not log_dir.exists():
        print(f"  ❌ Директория {log_dir} не существует")
        return None
    
    log_files = list((log_dir / "hosts").glob("node*/ec_udp_prototype.*.stdout"))
    if not log_files:
        print(f"  ❌ Логи не найдены в {log_dir}")
        return None
    
    # Проверяем, что мы используем правильную директорию
    expected_dir_name = f"shadow.data.{config['name']}" if use_saved_data else "shadow.data"
    actual_dir_name = log_dir.name
    if actual_dir_name != expected_dir_name:
        print(f"  ⚠️  Предупреждение: используем директорию {actual_dir_name}, ожидалась {expected_dir_name}")
    
    print(f"  📂 Используем логи из: {log_dir.name} (полный путь: {log_dir}) ({len(log_files)} файлов)")
    print(f"  🔍 Конфигурация: data_size={config['data_size_kb']}KB, chunk_size={config['chunk_size']} байт")
    
    # Для отладки: проверяем несколько строк из первого лог-файла
    if log_files and config.get('graph_num') == 3:
        sample_file = log_files[0]
        recovery_lines = []
        try:
            with open(sample_file, 'r') as f:
                for i, line in enumerate(f):
                    if 'Recovery successful' in line:
                        recovery_lines.append(line.strip())
                        if len(recovery_lines) >= 3:
                            break
        except:
            pass
        if recovery_lines:
            print(f"  🔍 Примеры строк восстановления из {sample_file.name}:")
            for line in recovery_lines[:2]:
                print(f"     {line[:100]}...")
    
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
                    # ВАЖНО: В одном слоте может быть несколько генераторов (благодаря additional_generators),
                    # поэтому мы используем минимальное время генерации для слота.
                    match = re.search(r'\[(\d+)\.(\d+)s\].*Generating data for slot (\d+)', line)
                    if match:
                        seconds = int(match.group(1))
                        millis_part = match.group(2)
                        # Преобразуем дробную часть в миллисекунды (первые 3 цифры)
                        millis = int(millis_part[:3].ljust(3, '0')) if len(millis_part) >= 3 else 0
                        slot = int(match.group(3))
                        timestamp_ms = seconds * 1000 + millis
                        
                        # Используем минимальное время генерации для слота
                        # (так как в слоте может быть несколько генераторов)
                        if slot not in slots_data:
                            slots_data[slot] = {
                                'generate_time': None,
                                'generate_node': None,
                                'recoveries': {},
                                'verifications': {}
                            }
                        
                        if slots_data[slot]['generate_time'] is None:
                            slots_data[slot]['generate_time'] = timestamp_ms
                            slots_data[slot]['generate_node'] = node_idx
                        else:
                            # Сохраняем минимальное время генерации
                            if timestamp_ms < slots_data[slot]['generate_time']:
                                slots_data[slot]['generate_time'] = timestamp_ms
                                slots_data[slot]['generate_node'] = node_idx
                        continue
                    
                    # Восстановление (EC mode)
                    # Формат: [946684802.040s] Node X: Recovery successful for slot Y from node Z (N bytes)
                    # ВАЖНО: В одном слоте может быть несколько генераторов (благодаря additional_generators),
                    # поэтому узел может восстановить данные от каждого генератора отдельно.
                    # Мы используем минимальное время восстановления для каждого узла в слоте.
                    if mode == 'ec':
                        # Ищем строку с "Recovery successful for slot"
                        # Может быть формат: "Recovery successful for slot 946684802" или "Recovery successful for slot 946684802 from node 2"
                        match = re.search(r'\[(\d+)\.(\d+)s\].*Recovery successful for slot (\d+)', line)
                        if match:
                            seconds = int(match.group(1))
                            millis_part = match.group(2)
                            millis = int(millis_part[:3].ljust(3, '0')) if len(millis_part) >= 3 else 0
                            slot = int(match.group(3))
                            timestamp_ms = seconds * 1000 + millis
                            
                            # Используем минимальное время восстановления для узла в слоте
                            # (так как узел может восстановить данные от нескольких генераторов)
                            if slot not in slots_data:
                                slots_data[slot] = {
                                    'generate_time': None,
                                    'generate_node': None,
                                    'recoveries': {},
                                    'verifications': {}
                                }
                            
                            if node_idx not in slots_data[slot]['recoveries']:
                                slots_data[slot]['recoveries'][node_idx] = timestamp_ms
                            else:
                                # Сохраняем минимальное время восстановления
                                slots_data[slot]['recoveries'][node_idx] = min(
                                    slots_data[slot]['recoveries'][node_idx],
                                    timestamp_ms
                                )
                    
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
    # Собираем кривые для каждого слота отдельно
    slot_curves = []  # Список кривых: каждая кривая - список (время_мс, процент)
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
        
        # Создаем кривую для этого слота
        slot_curve = []
        for event_time in sorted_times:
            # Количество узлов, восстановивших в этот момент
            nodes_at_this_time = len(event_times_dict[event_time])
            current_recovered += nodes_at_this_time
            time_from_generation = event_time - generate_time
            percentage = (current_recovered / node_count) * 100
            slot_curve.append((time_from_generation, percentage))
        
        if slot_curve:
            slot_curves.append(slot_curve)
            processed_slots += 1
    
    if not slot_curves:
        print(f"  ❌ Нет данных для анализа")
        return None
    
    # Усредняем данные по слотам для каждого временного момента
    # Находим диапазон времени из всех слотов
    all_times = []
    for curve in slot_curves:
        for time_ms, _ in curve:
            all_times.append(time_ms)
    
    if not all_times:
        print(f"  ❌ Нет временных меток")
        return None
    
    min_time = min(all_times)
    max_time = max(all_times)
    
    # Используем фиксированные интервалы времени для усреднения
    # Это помогает сохранить различия между конфигурациями
    interval_size = 1.0  # 1 мс интервалы для детального графика
    num_intervals = int((max_time - min_time) / interval_size) + 1
    
    aggregated_data = []
    
    for i in range(num_intervals):
        interval_time = min_time + i * interval_size
        
        percentages_at_time = []
        
        for curve in slot_curves:
            # Находим процент для этого времени в данной кривой
            # Используем линейную интерполяцию
            percentage = None
            
            # Находим две ближайшие точки для интерполяции
            prev_time, prev_pct = None, None
            next_time, next_pct = None, None
            
            for curve_time, curve_pct in curve:
                if curve_time <= interval_time:
                    prev_time, prev_pct = curve_time, curve_pct
                elif curve_time > interval_time and next_time is None:
                    next_time, next_pct = curve_time, curve_pct
                    break
            
            if prev_time is not None and next_time is not None:
                # Линейная интерполяция
                ratio = (interval_time - prev_time) / (next_time - prev_time)
                percentage = prev_pct + ratio * (next_pct - prev_pct)
            elif prev_time is not None:
                # Используем последнее известное значение
                percentage = prev_pct
            elif next_time is not None:
                # Используем первое известное значение (экстраполяция назад)
                percentage = next_pct
            
            if percentage is not None:
                percentages_at_time.append(percentage)
        
        if percentages_at_time:
            avg_percentage = sum(percentages_at_time) / len(percentages_at_time)
            aggregated_data.append((interval_time, avg_percentage))
    
    if not aggregated_data:
        print(f"  ❌ Нет агрегированных данных")
        return None
    
    # Выводим статистику для отладки
    if aggregated_data:
        times_only = [t for t, _ in aggregated_data]
        percentages_only = [p for _, p in aggregated_data]
        print(f"  📈 Статистика данных: время от {min(times_only):.1f} до {max(times_only):.1f} мс, "
              f"процент от {min(percentages_only):.1f} до {max(percentages_only):.1f}%")
        
        # Для graph_3 выводим детальную информацию о первых нескольких точках
        if config.get('graph_num') == 3:
            print(f"  🔍 Первые 5 точек данных для {config['name']}:")
            for i, (t, p) in enumerate(aggregated_data[:5]):
                print(f"     Точка {i+1}: время={t:.2f} мс, процент={p:.2f}%")
    
    print(f"  ✅ Обработано {processed_slots} слотов, создано {len(aggregated_data)} усредненных точек данных")
    return aggregated_data


def analyze_logs_for_avg_recovery_time(config: Dict, use_saved_data: bool = False) -> Optional[float]:
    """
    Анализирует логи и возвращает среднее время восстановления данных (в мс)
    усредненное по всем узлам и всем слотам
    
    Args:
        config: Конфигурация симуляции
        use_saved_data: Если True, использует сохраненные логи из shadow.data.{config_name}
    
    Returns:
        Среднее время восстановления в миллисекундах или None при ошибке
    """
    print(f"  📊 Анализ логов для среднего времени восстановления...")
    
    # Определяем директорию с логами
    if use_saved_data:
        log_dir = SCRIPT_DIR / f"shadow.data.{config['name']}"
        if not log_dir.exists():
            print(f"  ⚠️  Сохраненная директория {log_dir} не найдена, пробуем текущую...")
            log_dir = SCRIPT_DIR / "shadow.data"
    else:
        log_dir = SCRIPT_DIR / "shadow.data"
    
    if not log_dir.exists():
        print(f"  ❌ Директория {log_dir} не существует")
        return None
    
    log_files = list((log_dir / "hosts").glob("node*/ec_udp_prototype.*.stdout"))
    if not log_files:
        print(f"  ❌ Логи не найдены в {log_dir}")
        return None
    
    print(f"  📂 Используем логи из: {log_dir.name} ({len(log_files)} файлов)")
    
    # Парсим логи
    slots_data = defaultdict(lambda: {
        'generate_time': None,
        'generate_node': None,
        'recoveries': {},  # node_idx -> timestamp_ms
    })
    
    mode = config['mode']
    node_count = config['nodes']
    
    # Только для EC mode
    if mode != 'ec':
        print(f"  ⚠️  Функция предназначена только для EC mode")
        return None
    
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
                    # ВАЖНО: В одном слоте может быть несколько генераторов (благодаря additional_generators),
                    # поэтому мы используем минимальное время генерации для слота.
                    match = re.search(r'\[(\d+)\.(\d+)s\].*Generating data for slot (\d+)', line)
                    if match:
                        seconds = int(match.group(1))
                        millis_part = match.group(2)
                        millis = int(millis_part[:3].ljust(3, '0')) if len(millis_part) >= 3 else 0
                        slot = int(match.group(3))
                        timestamp_ms = seconds * 1000 + millis
                        
                        # Используем минимальное время генерации для слота
                        if slot not in slots_data:
                            slots_data[slot] = {
                                'generate_time': None,
                                'generate_node': None,
                                'recoveries': {}
                            }
                        
                        if slots_data[slot]['generate_time'] is None:
                            slots_data[slot]['generate_time'] = timestamp_ms
                            slots_data[slot]['generate_node'] = node_idx
                        else:
                            # Сохраняем минимальное время генерации
                            if timestamp_ms < slots_data[slot]['generate_time']:
                                slots_data[slot]['generate_time'] = timestamp_ms
                                slots_data[slot]['generate_node'] = node_idx
                        continue
                    
                    # Восстановление (EC mode)
                    # ВАЖНО: В одном слоте может быть несколько генераторов (благодаря additional_generators),
                    # поэтому узел может восстановить данные от каждого генератора отдельно.
                    # Мы используем минимальное время восстановления для каждого узла в слоте.
                    match = re.search(r'\[(\d+)\.(\d+)s\].*Recovery successful for slot (\d+)', line)
                    if match:
                        seconds = int(match.group(1))
                        millis_part = match.group(2)
                        millis = int(millis_part[:3].ljust(3, '0')) if len(millis_part) >= 3 else 0
                        slot = int(match.group(3))
                        timestamp_ms = seconds * 1000 + millis
                        
                        # Используем минимальное время восстановления для узла в слоте
                        if slot not in slots_data:
                            slots_data[slot] = {
                                'generate_time': None,
                                'generate_node': None,
                                'recoveries': {}
                            }
                        
                        if node_idx not in slots_data[slot]['recoveries']:
                            slots_data[slot]['recoveries'][node_idx] = timestamp_ms
                        else:
                            # Сохраняем минимальное время восстановления
                            slots_data[slot]['recoveries'][node_idx] = min(
                                slots_data[slot]['recoveries'][node_idx],
                                timestamp_ms
                            )
        except Exception as e:
            print(f"  ⚠️  Ошибка чтения {log_file}: {e}")
            continue
    
    if not slots_data:
        print(f"  ❌ Нет данных о слотах")
        return None
    
    min_slot = min(slots_data.keys())
    print(f"  📍 Минимальный слот: {min_slot}, обрабатываем слоты 0-{SLOTS-1}")
    
    # Собираем все времена восстановления
    recovery_times = []  # Список времен восстановления в мс
    
    for abs_slot in sorted(slots_data.keys()):
        rel_slot = abs_slot - min_slot
        
        if rel_slot >= SLOTS or rel_slot < 0:
            continue
        
        data = slots_data[abs_slot]
        if data['generate_time'] is None:
            continue
        
        generate_time = data['generate_time']
        recoveries = data['recoveries']
        
        if not recoveries:
            continue
        
        # Для каждого узла вычисляем время восстановления
        for node_idx, recovery_time in recoveries.items():
            time_from_generation = recovery_time - generate_time
            if time_from_generation >= 0:  # Проверяем, что время валидное
                recovery_times.append(time_from_generation)
    
    if not recovery_times:
        print(f"  ❌ Нет данных о восстановлениях")
        return None
    
    avg_recovery_time = sum(recovery_times) / len(recovery_times)
    print(f"  📈 Среднее время восстановления: {avg_recovery_time:.2f} мс "
          f"(на основе {len(recovery_times)} восстановлений)")
    
    return avg_recovery_time


def plot_graph(graph_num: int, configs: List[Dict], all_data: Dict[str, List[Tuple[float, float]]]):
    """Строит график для указанного номера"""
    plt.figure(figsize=(12, 8))
    
    # Отладочная информация для graph_3 и graph_1
    if graph_num == 3 or graph_num == 1:
        print(f"  🔍 Отладка graph_{graph_num}: доступные данные в all_data:")
        for config in configs:
            if config['graph_num'] == graph_num:
                name = config['name']
                if name in all_data:
                    data_len = len(all_data[name]) if all_data[name] else 0
                    print(f"    - {name}: {data_len} точек данных")
                else:
                    print(f"    - {name}: НЕТ в all_data")
    
    plotted_count = 0
    for config in configs:
        if config['graph_num'] != graph_num:
            continue
        
        name = config['name']
        if name not in all_data or not all_data[name]:
            print(f"  ⚠️  Нет данных для {name} (graph_num={graph_num})")
            continue
        
        data_points = all_data[name]
        
        if not data_points:
            continue
        
        # Сортируем по времени
        sorted_data = sorted(data_points)
        times = [t for t, _ in sorted_data]
        percentages = [p for _, p in sorted_data]
        
        # Отладочная информация для graph_3
        if graph_num == 3:
            print(f"    🔍 Данные для {name}: время от {min(times):.1f} до {max(times):.1f} мс, "
                  f"процент от {min(percentages):.1f} до {max(percentages):.1f}%, точек: {len(times)}")
        
        # Данные уже усреднены по слотам, но нужно сделать кривую монотонно возрастающей
        # Применяем одинаковую обработку для всех конфигураций
        if len(times) > 0:
            # Создаем монотонно возрастающую кривую
            # Это гарантирует, что процент восстановивших узлов не может убывать
            monotonic_times = []
            monotonic_percentages = []
            current_max_pct = 0.0
            
            for t, p in sorted_data:
                # Кривая не может убывать - процент может только расти
                if p > current_max_pct:
                    current_max_pct = p
                    monotonic_times.append(t)
                    monotonic_percentages.append(current_max_pct)
            
            # Если данных очень мало (меньше 3 точек), используем исходные данные
            # чтобы не потерять информацию
            if len(monotonic_times) < 3:
                monotonic_times = times
                monotonic_percentages = percentages
            
            plt.plot(monotonic_times, monotonic_percentages, 
                    color=config['color'], 
                    label=config['label'],
                    linewidth=2,
                    marker='o' if len(monotonic_times) < 50 else None,
                    markersize=3)
            plotted_count += 1
            print(f"    ✓ Построен график для {name}: {len(monotonic_times)} точек")
    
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
        # Для графика 3 автоматически определяем диапазон на основе данных
        # Собираем все временные метки из всех конфигураций
        all_times_for_graph = []
        for config in configs:
            if config['graph_num'] != graph_num:
                continue
            name = config['name']
            if name in all_data and all_data[name]:
                times_for_config = [t for t, _ in all_data[name]]
                all_times_for_graph.extend(times_for_config)
        
        if all_times_for_graph:
            min_time = min(all_times_for_graph)
            max_time = max(all_times_for_graph)
            # Добавляем небольшой отступ
            time_padding = (max_time - min_time) * 0.1 if max_time > min_time else 5.0
            plt.xlim(max(0, min_time - time_padding), max_time + time_padding)
            print(f"    📊 Диапазон X для graph_3: {max(0, min_time - time_padding):.1f} - {max_time + time_padding:.1f} мс")
        else:
            # Если данных нет, используем стандартный диапазон
            plt.xlim(25, 55)
    else:
        plt.xlim(left=0)
    
    plt.ylim(0, 105)
    
    output_file = SCRIPT_DIR / f"graph_{graph_num}.png"
    plt.savefig(output_file, dpi=300, bbox_inches='tight')
    print(f"  ✅ График {graph_num} сохранен: {output_file} (построено графиков: {plotted_count})")
    plt.close()


def plot_graph_4(configs: List[Dict], avg_recovery_times: Dict[str, float]):
    """
    Строит график 4: зависимость среднего времени восстановления от количества узлов
    """
    plt.figure(figsize=(12, 8))
    
    # Собираем данные для графика: количество узлов -> среднее время восстановления
    nodes_data = []  # Список (количество_узлов, среднее_время_мс, цвет, метка)
    
    for config in configs:
        if config['graph_num'] != 4:
            continue
        
        name = config['name']
        if name not in avg_recovery_times:
            print(f"  ⚠️  Нет данных о среднем времени восстановления для {name}")
            continue
        
        avg_time = avg_recovery_times[name]
        nodes_data.append((config['nodes'], avg_time, config['color'], config['label']))
    
    if not nodes_data:
        print(f"  ⚠️  Нет данных для графика 4")
        return
    
    # Сортируем по количеству узлов
    nodes_data.sort(key=lambda x: x[0])
    
    # Строим график
    nodes_counts = [n for n, _, _, _ in nodes_data]
    avg_times = [t for _, t, _, _ in nodes_data]
    colors = [c for _, _, c, _ in nodes_data]
    labels = [l for _, _, _, l in nodes_data]
    
    # Строим точки с разными цветами
    for i, (node_count, avg_time, color, label) in enumerate(nodes_data):
        plt.scatter(node_count, avg_time, color=color, s=100, label=label, zorder=3)
        plt.plot([node_count], [avg_time], color=color, linewidth=2, marker='o', markersize=8)
    
    # Соединяем точки линией для визуализации тренда
    plt.plot(nodes_counts, avg_times, 'k--', linewidth=1, alpha=0.3, zorder=1)
    
    plt.xlabel('Количество узлов в сети', fontsize=12)
    plt.ylabel('Среднее время восстановления данных (мс)', fontsize=12)
    plt.title('Зависимость среднего времени восстановления данных от количества узлов\n'
              'Размер данных: 256 Кб, размер чанка: 1200 байт, режим Erasure Coding, топология atlas', 
              fontsize=14)
    
    plt.grid(True, alpha=0.3)
    plt.legend(fontsize=10)
    
    # Устанавливаем диапазон по оси X
    if len(nodes_counts) > 1:
        x_min = min(nodes_counts)
        x_max = max(nodes_counts)
        x_padding = (x_max - x_min) * 0.1
        plt.xlim(x_min - x_padding, x_max + x_padding)
    
    # Устанавливаем диапазон по оси Y
    if len(avg_times) > 0:
        y_min = min(avg_times)
        y_max = max(avg_times)
        y_padding = (y_max - y_min) * 0.1 if y_max > y_min else y_max * 0.1
        plt.ylim(max(0, y_min - y_padding), y_max + y_padding)
    
    output_file = SCRIPT_DIR / "graph_4.png"
    plt.savefig(output_file, dpi=300, bbox_inches='tight')
    print(f"  ✅ График 4 сохранен: {output_file} (построено точек: {len(nodes_data)})")
    plt.close()


def main(use_bitfields: bool = False, additional_generators: Optional[int] = None):
    print("=" * 70)
    print("  ЗАПУСК СИМУЛЯЦИЙ И ПОСТРОЕНИЕ ГРАФИКОВ")
    if use_bitfields:
        print("  РЕЖИМ: С БИТФИЛДАМИ")
    else:
        print("  РЕЖИМ: БЕЗ БИТФИЛДОВ (старый режим)")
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
        avg_recovery_times = {}  # Для graph_4: имя_конфигурации -> среднее_время_мс
        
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
            # Используем additional_generators из конфигурации или из параметра функции
            config_additional_generators = config.get('additional_generators', additional_generators)
            yaml_path = generate_shadow_config(config, use_bitfields=use_bitfields, additional_generators=config_additional_generators)
            if not yaml_path:
                print(f"  ❌ Пропуск конфигурации {config['name']} из-за ошибки генерации")
                continue
            
            # Запускаем симуляцию
            if not run_simulation(yaml_path, config['name']):
                print(f"  ❌ Пропуск конфигурации {config['name']} из-за ошибки симуляции")
                continue
            
            # Анализируем логи в зависимости от типа графика
            if config['graph_num'] == 4:
                # Для graph_4 вычисляем среднее время восстановления
                avg_time = analyze_logs_for_avg_recovery_time(config, use_saved_data=True)
                if avg_time is not None:
                    avg_recovery_times[config['name']] = avg_time
                else:
                    # Если сохраненных логов нет, пробуем текущие
                    print(f"  ⚠️  Сохраненные логи не найдены, используем текущие...")
                    avg_time = analyze_logs_for_avg_recovery_time(config, use_saved_data=False)
                    if avg_time is not None:
                        avg_recovery_times[config['name']] = avg_time
            else:
                # Для остальных графиков анализируем процент восстановивших узлов
                data_points = analyze_logs_for_recovery_percentage(config, use_saved_data=True)
                if data_points:
                    all_data[config['name']] = data_points
                    print(f"  ✅ Данные для {config['name']} успешно собраны ({len(data_points)} точек)")
                else:
                    # Если сохраненных логов нет, пробуем текущие (для обратной совместимости)
                    print(f"  ⚠️  Сохраненные логи не найдены для {config['name']}, используем текущие...")
                    data_points = analyze_logs_for_recovery_percentage(config, use_saved_data=False)
                    if data_points:
                        all_data[config['name']] = data_points
                        print(f"  ✅ Данные для {config['name']} собраны из текущих логов ({len(data_points)} точек)")
                    else:
                        print(f"  ❌ Не удалось собрать данные для {config['name']} - логи отсутствуют или пусты")
        
        # Строим графики
        print()
        print("=" * 70)
        print("  ПОСТРОЕНИЕ ГРАФИКОВ")
        print("=" * 70)
        
        for graph_num in [1, 2, 3]:
            print(f"\n📈 График {graph_num}...")
            plot_graph(graph_num, CONFIGURATIONS, all_data)
        
        # Строим graph_4
        print(f"\n📈 График 4...")
        plot_graph_4(CONFIGURATIONS, avg_recovery_times)
        
        print()
        print("=" * 70)
        print("  ✅ ВСЕ ЗАДАЧИ ВЫПОЛНЕНЫ")
        print("=" * 70)
        
    finally:
        # Восстанавливаем config.hpp
        restore_config(backup_path)
    
    return 0


if __name__ == '__main__':
    use_bitfields = '--bitfields' in sys.argv or '--use-bitfields' in sys.argv
    
    # Parse --additional-generators argument
    additional_generators = None
    if '--additional-generators' in sys.argv:
        idx = sys.argv.index('--additional-generators')
        if idx + 1 < len(sys.argv):
            try:
                additional_generators = int(sys.argv[idx + 1])
            except (ValueError, IndexError):
                print("❌ Ошибка: --additional-generators требует числовое значение")
                sys.exit(1)
        else:
            print("❌ Ошибка: --additional-generators требует значение")
            sys.exit(1)
    
    sys.exit(main(use_bitfields=use_bitfields, additional_generators=additional_generators))
