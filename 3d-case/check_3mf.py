#!/usr/bin/env python3
"""只读核验 3MF 的官方机器模板和逐盘实际挤出指令。

通过只表示文件中指定的材料、温度和初始化符合检查规则，不能证明机器
实际加载了该材料，也不能证明几何、支撑稳定性、层间结合或实物强度。
"""
import argparse
from collections import Counter
import json
from pathlib import Path
import re
import sys
import xml.etree.ElementTree as ET
import zipfile

MACROS = ('machine_start_gcode', 'machine_end_gcode', 'layer_change_gcode',
          'time_lapse_gcode', 'change_filament_gcode')
DEFAULT_PROFILES = Path('/Applications/BambuStudio.app/Contents/Resources/profiles/BBL/machine')
MODEL_FEATURES = frozenset(('Inner wall', 'Outer wall', 'Internal solid infill',
                          'Sparse infill', 'Bridge', 'Internal bridge', 'Gap infill',
                          'Bottom surface', 'Top surface', 'Floating vertical shell',
                          'Overhang wall'))
NON_MODEL_FEATURES = frozenset(('Custom', 'Support', 'Support interface', 'Support transition',
                              'Prime tower', 'Skirt', 'Brim', 'Skirt/Brim'))
NUMBER = r'[-+]?(?:\d+(?:\.\d*)?|\.\d+)'
PARAMETERS = re.compile(r'([A-Z])\s*(' + NUMBER + r')', re.I)
LIMITATION = ('仅校验文件指令；不能证明实际换料、AMS 槽位映射、材料纯度、'
              '支撑稳定性、层间结合或实物强度。')


def resolve_profile(directory, name, active=()):
    """官方配置先继承父项，再加载 include，最后覆盖本文件字段。"""
    if name in active:
        raise ValueError('配置继承/include 循环: ' + ' -> '.join((*active, name)))
    if Path(name).name != name:
        raise ValueError(f'非法配置名称: {name}')
    data = json.loads((Path(directory) / (name + '.json')).read_text())
    result = {}
    parents = [data['inherits']] if data.get('inherits') else []
    includes = data.get('include', [])
    if isinstance(includes, str):
        includes = [includes]
    for parent in parents + includes:
        result.update(resolve_profile(directory, parent, (*active, name)))
    result.update(data)
    return result


def metadata(element):
    return {item.get('key'): item.get('value') for item in element.findall('metadata')
            if item.get('key')}


def executable(line):
    # FEATURE/OBJECT_ID 注释仅作切片分类，永不作为加热/选料/移动命令执行。
    return re.sub(r'\([^)]*\)', '', line.split(';', 1)[0]).strip()


def normalized_macro(value):
    # 比较完整模板而非预设名字；允许平台换行/末尾空行差异。
    return '\n'.join(line.rstrip() for line in str(value).splitlines()).strip()


def check_gcode(text, plate, materials, settings):
    """按 identify_id 绑定对象材料，不用整盘允许材料集合掩盖错料。"""
    errors, seen_errors = [], set()
    segments = Counter()
    feature, object_id = None, None
    tool, target, z_height = None, None, None
    remapped, requested, selected, initialized = False, None, None, False
    relative_e, e_position = False, 0.0
    relative_xy, position = False, {'X': 0.0, 'Y': 0.0}
    filament_count = len(settings['filament_type'])
    interface_slot = int(settings.get('support_interface_filament', '0')) - 1
    temperatures = [float(t) for t in settings['nozzle_temperature_initial_layer']]
    normal_temperatures = [float(t) for t in settings['nozzle_temperature']]
    initial_layer_height = float(settings['initial_layer_print_height'])
    first_temperatures = {}
    object_segments = Counter()
    model_segments = 0

    def fail(kind, line_no, message):
        # 每类/对象/材料只保留第一处，避免几万条同根错误掩盖根因。
        if kind not in seen_errors:
            seen_errors.add(kind)
            errors.append(f'盘 {plate} 第 {line_no} 行: {message}')

    for line_no, raw in enumerate(text.splitlines(), 1):
        line = raw.strip()
        match = re.fullmatch(r';\s*FEATURE:\s*(.+)', line)
        if match:
            feature = match[1]
        match = re.fullmatch(r';\s*Z_HEIGHT:\s*(' + NUMBER + ')', line)
        if match:
            z_height = float(match[1])
        match = re.fullmatch(r';\s*OBJECT_ID:\s*(\d+)', line)
        if not match:
            match = re.fullmatch(r';\s*start printing object, unique label id:\s*(\d+)', line)
        if match:
            object_id = match[1]
        code = executable(raw)
        if not code:
            continue
        command = code.split()[0].upper()
        args = {key.upper(): float(value) for key, value in PARAMETERS.findall(code[len(command):])}
        if command == 'M620':
            if re.search(r'(?:^|\s)M(?:\s|$)', code[4:]):
                remapped = True
            if 'S' in args and 0 <= args['S'] < filament_count:
                requested = int(args['S'])
        elif re.fullmatch(r'T\d+', command):
            slot = int(command[1:])
            if slot < filament_count:
                tool = slot
                if remapped and requested == slot:
                    selected = slot
            elif slot == 255:
                # 官方结束模板的卸料动作；之后不能再沿用先前的材料判定。
                tool, requested, selected, initialized = None, None, None, False
            elif slot != 1000:
                # T1000 已见于本机 A1 mini 官方启动模板。其他机器的特殊
                # 编号未经验证，不应把任意越界 Tn 都当作无害动作。
                fail(('unknown_tool', slot), line_no, f'未知选料命令 T{slot}，材料状态不可信')
                tool, requested, selected, initialized = None, None, None, False
        elif command == 'M621' and 'S' in args:
            if selected == int(args['S']) and selected is not None:
                initialized = True
        elif command in ('M104', 'M109'):
            if 'S' in args or 'R' in args:
                target = args.get('S', args.get('R'))
        elif command == 'M83':
            relative_e = True
        elif command == 'M82':
            relative_e = False
        elif command == 'G90':
            relative_xy = False
        elif command == 'G91':
            relative_xy = True
        elif command == 'G92':
            if 'E' in args:
                e_position = args['E']
            for axis in position:
                if axis in args:
                    position[axis] = args[axis]
        if command not in ('G0', 'G1', 'G2', 'G3'):
            continue
        old_position = position.copy()
        for axis in position:
            if axis in args:
                position[axis] = args[axis] + (position[axis] if relative_xy else 0)
        if 'Y' in args and (abs(position['Y'] - 245) < .001 or abs(position['Y'] - 265) < .001):
            fail(('motion', position['Y']), line_no,
                 f'发现旧通用模板不适用的 Y{position["Y"]:g} 路径')
        delta_e = 0.0
        if 'E' in args:
            delta_e = args['E'] if relative_e else args['E'] - e_position
            e_position = e_position + args['E'] if relative_e else args['E']
        xy_motion = position != old_position or (command in ('G2', 'G3') and any(k in args for k in ('I', 'J', 'R')))
        if delta_e <= 0 or not xy_motion or z_height is None:
            continue
        if feature not in MODEL_FEATURES and feature not in NON_MODEL_FEATURES:
            fail(('unknown_feature', feature), line_no, f'无法核验未知挤出路径类型 {feature!r}')
            continue
        segments[f'{feature}:料{tool + 1 if tool is not None else "未知"}'] += 1
        if feature == 'Support interface' and interface_slot >= 0 and tool != interface_slot:
            fail(('interface', tool), line_no,
                 f'支撑接触层耗材错误: 使用料 {tool + 1 if tool is not None else "未知"}，应为料 {interface_slot + 1}')
        if feature not in MODEL_FEATURES:
            continue
        model_segments += 1
        if not initialized or tool is None:
            fail('initialization', line_no, '模型挤出前缺少初始选料/映射初始化 (M620 M、M620 S、Tn、M621 S)')
        expected = materials.get(object_id)
        effective_object_id = object_id
        if expected is None and object_id is None and len(materials) == 1:
            expected = next(iter(materials.values()))
            effective_object_id = next(iter(materials))
        if expected is not None:
            object_segments[effective_object_id] += 1
        if expected is None:
            fail(('object', object_id), line_no, f'无法定位模型对象 {object_id!r} 的材料')
        elif tool != expected:
            fail(('material', object_id, tool), line_no,
                 f'模型耗材错误: 对象 {object_id} 的 {feature} 使用料 {tool + 1 if tool is not None else "未知"}，应为料 {expected + 1}')
        if expected is not None:
            # 首层指打印板上的实际首层。坐落在支撑上的模型即使首次出现，
            # 其 Z_HEIGHT 已高于首层，也应使用正常层温度。
            is_first_layer = abs(z_height - initial_layer_height) < 1e-6
            required_temperature = (temperatures if is_first_layer else normal_temperatures)[expected]
            if is_first_layer:
                first_temperatures.setdefault(str(expected + 1), target)
            if target is None or abs(target - required_temperature) > .01:
                layer_kind = '首层' if is_first_layer else '后续层'
                fail(('temperature', effective_object_id, layer_kind, target), line_no,
                     f'模型{layer_kind}温度错误: 对象 {effective_object_id} 应用料 {expected + 1} 的目标为 {target}°C，配置为 {required_temperature:g}°C')
    if model_segments == 0:
        errors.append(f'盘 {plate}: 没有可验证的模型挤出路径，不能判定通过')
    for expected_object_id in materials:
        if object_segments[expected_object_id] == 0:
            errors.append(f'盘 {plate}: 对象 {expected_object_id} 缺少模型挤出路径，不能判定通过')
    return {'plate': plate, 'model_segments': model_segments,
            'object_model_segments': dict(object_segments),
            'first_layer_target_c': first_temperatures, 'segments': dict(segments), 'errors': errors}


def check_project(path, profiles=DEFAULT_PROFILES, *, expected_model_material=None,
                  expected_interface_material=None, expected_plates=None):
    report = {'file': str(path), 'errors': [], 'plates': [], 'limitation': LIMITATION}
    try:
        with zipfile.ZipFile(path) as archive:
            settings = json.loads(archive.read('Metadata/project_settings.config'))
            root = ET.fromstring(archive.read('Metadata/model_settings.config'))
            diameter = settings.get('nozzle_diameter', [])
            if not isinstance(diameter, list) or len(diameter) != 1:
                raise ValueError('需要单喷嘴直径配置')
            official_name = f'Bambu Lab A1 mini {float(diameter[0]):g} nozzle'
            official = resolve_profile(profiles, official_name)
            for key in MACROS:
                if not settings.get(key) or normalized_macro(settings[key]) != normalized_macro(official.get(key, '')):
                    report['errors'].append(f'工程机器模板 {key} 与本机官方 {official_name} 不一致')
            count = len(settings['filament_type'])
            if len(settings['nozzle_temperature_initial_layer']) != count:
                raise ValueError('首层温度数量与耗材数量不匹配')
            if len(settings['nozzle_temperature']) != count:
                raise ValueError('正常层温度数量与耗材数量不匹配')
            if float(settings['initial_layer_print_height']) <= 0:
                raise ValueError('首层高度必须大于零')
            interface_slot = int(settings.get('support_interface_filament', '0')) - 1
            if interface_slot >= count:
                raise ValueError('支撑接触层材料编号越界')
            interface_type = settings['filament_type'][interface_slot] if interface_slot >= 0 else None
            if expected_interface_material and interface_type != expected_interface_material:
                report['errors'].append(f'预期接触层材料 {expected_interface_material}，实际配置 {interface_type}')
            zero_gap = str(settings.get('enable_support', '0')) == '1' and any(
                float(settings.get(key, '.2')) == 0
                for key in ('support_top_z_distance', 'support_bottom_z_distance'))
            objects = {}
            for obj in root.findall('object'):
                values = metadata(obj)
                if 'support_interface_filament' in values and int(values['support_interface_filament']) != interface_slot + 1:
                    raise ValueError(f'对象 {obj.get("id")} 覆盖了接触层材料，当前检查器不支持该混合配置')
                part_materials = set()
                for part in obj.findall('part'):
                    if part.get('subtype') == 'normal_part':
                        slot = int(metadata(part).get('extruder', values.get('extruder', '1')))
                        if slot == 0:
                            slot = int(values.get('extruder', '1'))
                        if not 1 <= slot <= count:
                            raise ValueError(f'对象 {obj.get("id")} 材料编号越界: {slot}')
                        part_materials.add(slot - 1)
                if len(part_materials) != 1:
                    raise ValueError(f'对象 {obj.get("id")} 包含多个或缺少模型材料，当前检查器不能逐 part 证明其对应关系')
                objects[obj.get('id')] = part_materials.pop()
                model_type = settings['filament_type'][objects[obj.get('id')]]
                if expected_model_material and model_type != expected_model_material:
                    report['errors'].append(f'对象 {obj.get("id")}: 预期模型材料 {expected_model_material}，实际配置 {model_type}')
                if zero_gap and (interface_type is None or interface_type == model_type):
                    report['errors'].append(f'对象 {obj.get("id")}: 零间隙支撑接触层必须显式选择不同于模型的材料类型')
            plates = root.findall('plate')
            if not plates:
                raise ValueError('工程没有打印盘')
            actual_plate_ids = {metadata(plate).get('plater_id') for plate in plates}
            for plate_id in expected_plates or {}:
                if plate_id not in actual_plate_ids:
                    report['errors'].append(f'预期料槽检查指定的盘 {plate_id} 不存在')
            for plate in plates:
                values = metadata(plate)
                plate_id = values.get('plater_id', '?')
                gcode = values.get('gcode_file', f'Metadata/plate_{plate_id}.gcode')
                materials = {}
                for instance in plate.findall('model_instance'):
                    instance_values = metadata(instance)
                    materials[instance_values.get('identify_id')] = objects[instance_values['object_id']]
                if not materials:
                    report['errors'].append(f'盘 {plate_id}: 没有模型对象')
                    continue
                if expected_plates and plate_id in expected_plates:
                    expected_slot = expected_plates[plate_id] - 1
                    if any(slot != expected_slot for slot in materials.values()):
                        report['errors'].append(f'盘 {plate_id}: 模型应使用预期料槽 {expected_slot + 1}，实际 {[slot + 1 for slot in materials.values()]}')
                if gcode not in archive.namelist():
                    report['errors'].append(f'盘 {plate_id}: 缺少切片 G-code: {gcode}')
                    continue
                result = check_gcode(archive.read(gcode).decode('utf-8'), plate_id, materials, settings)
                report['plates'].append(result)
                report['errors'].extend(result['errors'])
    except (OSError, ValueError, KeyError, TypeError, ET.ParseError, zipfile.BadZipFile) as error:
        report['errors'].append(f'检查无法完成: {error}')
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('project', type=Path)
    parser.add_argument('--machine-profiles', type=Path, default=DEFAULT_PROFILES,
                        help='本机 BambuStudio profiles/BBL/machine 目录')
    parser.add_argument('--json', action='store_true', help='输出完整路径统计 JSON')
    parser.add_argument('--expect-model-material', help='外部预期成品材料类型，例如 PETG')
    parser.add_argument('--expect-interface-material', help='外部预期支撑接触层材料类型，例如 PLA')
    parser.add_argument('--expect-plate', action='append', default=[], metavar='盘号:项目料号',
                        help='逐盘成品料号，可重复；如 --expect-plate 1:4')
    args = parser.parse_args()
    expected_plates = {}
    for item in args.expect_plate:
        if not re.fullmatch(r'\d+:[1-9]\d*', item):
            parser.error('--expect-plate 格式必须是 盘号:项目料号，例如 1:4')
        plate_id, slot = item.split(':')
        if plate_id in expected_plates:
            parser.error(f'重复的盘号 {plate_id}')
        expected_plates[plate_id] = int(slot)
    report = check_project(args.project, args.machine_profiles,
                           expected_model_material=args.expect_model_material,
                           expected_interface_material=args.expect_interface_material,
                           expected_plates=expected_plates)
    if args.json:
        print(json.dumps(report, ensure_ascii=False, indent=2))
    else:
        print(f'文件: {report["file"]}')
        for plate in report['plates']:
            print(f'盘 {plate["plate"]}: 核验 {plate["model_segments"]} 条模型挤出段；首层目标温度 {plate["first_layer_target_c"]}')
        for error in report['errors']:
            print('错误: ' + error)
        print('文件指令检查: ' + ('失败' if report['errors'] else '通过'))
        print(LIMITATION)
    return 1 if report['errors'] else 0


if __name__ == '__main__':
    sys.exit(main())
