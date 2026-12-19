#!/usr/bin/env python3
"""只读审计 3MF 中实际挤出路径的前层承托；不能代替实物试打。

覆盖指当前模型路径中心位于上一打印层模型或支撑挤出的名义线宽内。
圆弧离散为折线，熔料流动、桥接能力、支撑刚度和接触面效果不在此证明范围。
"""
import argparse
from collections import defaultdict
from dataclasses import dataclass
import json
import math
from pathlib import Path
import re
import zipfile

from check_3mf import MODEL_FEATURES, PARAMETERS, executable

SUPPORT_FEATURES = frozenset(('Support', 'Support interface', 'Support transition'))
LIMITATION = ('仅为文件路径几何证据：路径中心与前层名义挤出宽度相交，'
              '不证明实际支撑刚度、熔料成形、桥接效果或圆弧表面质量。')


@dataclass(frozen=True)
class ExtrusionPath:
    line: int
    points: tuple
    z: float
    layer_z: float
    width: object
    height: object
    material: object
    feature: object
    object_id: object


def _arc_points(start, end, args, clockwise, step):
    if 'I' not in args and 'J' not in args:
        raise ValueError('圆弧缺少 I/J，不能作为直线审计')
    center = (start[0] + args.get('I', 0), start[1] + args.get('J', 0))
    radius = math.hypot(start[0] - center[0], start[1] - center[1])
    if radius <= 0:
        raise ValueError('圆弧半径为零')
    first = math.atan2(start[1] - center[1], start[0] - center[0])
    last = math.atan2(end[1] - center[1], end[0] - center[0])
    sweep = (first - last if clockwise else last - first) % math.tau
    if sweep < 1e-10:
        sweep = math.tau
    if clockwise:
        sweep = -sweep
    count = max(1, math.ceil(radius * abs(sweep) / step))
    points = [start]
    for index in range(1, count):
        angle = first + sweep * index / count
        points.append((center[0] + radius * math.cos(angle),
                       center[1] + radius * math.sin(angle)))
    points.append(end)
    return tuple(points)


def parse_gcode(text, *, arc_step=.2):
    """返回所有正挤出 XY 路径；line 为 1-based，material 为 1-based 或 None。

    z 为实际移动 Z；layer_z 优先使用 Z_HEIGHT，避免旅行抬 Z 生成虚假层。
    没有 LINE_WIDTH/LAYER_HEIGHT 时保留 None，不猜喷嘴或层高。
    """
    if arc_step <= 0:
        raise ValueError('arc_step 必须大于零')
    paths = []
    position = {'X': 0., 'Y': 0., 'Z': 0.}
    relative_e, relative_xyz, e_position = False, False, 0.
    feature = object_id = layer_z = width = height = material = None
    for line_no, raw in enumerate(text.splitlines(), 1):
        comment = re.fullmatch(r'\s*;\s*(FEATURE|OBJECT_ID|Z_HEIGHT|LINE_WIDTH|LAYER_HEIGHT):\s*(.*?)\s*', raw)
        if comment:
            key, value = comment.groups()
            if key == 'FEATURE':
                feature = value
            elif key == 'OBJECT_ID':
                object_id = value
            elif key == 'Z_HEIGHT':
                layer_z = float(value)
            elif key == 'LINE_WIDTH':
                width = float(value)
            elif key == 'LAYER_HEIGHT':
                height = float(value)
        object_match = re.fullmatch(r'\s*;\s*start printing object, unique label id:\s*(\d+)\s*', raw)
        if object_match:
            object_id = object_match[1]
        code = executable(raw)
        if not code:
            continue
        match = re.match(r'([GMT]\d+)\b', code, re.I)
        if not match:
            continue
        command = match[1].upper()
        args = {key.upper(): float(value) for key, value in PARAMETERS.findall(code[match.end():])}
        if command.startswith('T'):
            tool = int(command[1:])
            if tool < 255:
                material = tool + 1
            elif tool != 1000:
                material = None
        elif command in ('M82', 'M83'):
            relative_e = command == 'M83'
        elif command in ('G90', 'G91'):
            relative_xyz = command == 'G91'
        elif command == 'G92':
            if 'E' in args:
                e_position = args['E']
            for axis in position:
                if axis in args:
                    position[axis] = args[axis]
        if command not in ('G0', 'G1', 'G2', 'G3'):
            continue
        start = (position['X'], position['Y'])
        for axis in position:
            if axis in args:
                position[axis] = args[axis] + (position[axis] if relative_xyz else 0.)
        end = (position['X'], position['Y'])
        delta_e = 0.
        if 'E' in args:
            delta_e = args['E'] if relative_e else args['E'] - e_position
            e_position = e_position + args['E'] if relative_e else args['E']
        arc = command in ('G2', 'G3') and any(key in args for key in ('I', 'J', 'R'))
        if delta_e <= 0 or (start == end and not arc):
            continue
        try:
            points = _arc_points(start, end, args, command == 'G2', arc_step) if arc else (start, end)
        except ValueError as error:
            raise ValueError(f'第 {line_no} 行: {error}') from error
        paths.append(ExtrusionPath(line_no, points, position['Z'],
                                   layer_z if layer_z is not None else position['Z'],
                                   width, height, material, feature, object_id))
    return paths


def load_3mf(path, *, arc_step=.2):
    """按每个已切片打印盘返回路径；缺失切片明确报错。"""
    with zipfile.ZipFile(path) as archive:
        names = sorted(name for name in archive.namelist()
                       if re.fullmatch(r'Metadata/plate_\d+\.gcode', name))
        if not names:
            raise ValueError('3MF 缺少已切片打印盘 G-code')
        return {name: parse_gcode(archive.read(name).decode('utf-8'), arc_step=arc_step)
                for name in names}


def toolchange_flush_report(text, filament_diameters, filament_types, *, minimum_mm3=700.):
    """逐次核验异材换料的显式 FLUSH 块，不把首次装料、注释或塔内 prime 算入。

    体积是正 E 指令乘目标料丝截面积，不代表实测流量或残留浓度。800 mm³
    工程的 FLUSH 块约758 mm³，因塔内 prime 等分配而小于矩阵；700 是该
    工程的保守指令下限，不能当作任意材料组合均能洗净的物理保证。
    """
    if (not filament_diameters or len(filament_diameters) != len(filament_types)
            or any(float(value) <= 0 for value in filament_diameters)
            or any(not value for value in filament_types) or minimum_mm3 <= 0):
        raise ValueError('需要有效且等长的料丝直径、材料类型和正冲刷下限')
    changes, errors = [], []
    material = current = None
    relative_e, e_position = False, 0.
    in_flush, block_line = False, None

    def fail(line, message):
        errors.append(f'第 {line} 行: {message}')

    for line_no, raw in enumerate(text.splitlines(), 1):
        marker = re.fullmatch(r'\s*;\s*(FLUSH_START|FLUSH_END)\s*', raw)
        if marker:
            if marker[1] == 'FLUSH_START':
                if in_flush:
                    fail(line_no, 'FLUSH 块嵌套，不能确认冲刷量')
                in_flush, block_line = True, line_no
                if material is None:
                    fail(line_no, 'FLUSH 块缺少已知选料')
                if current is not None:
                    current['flush_blocks'] += 1
            else:
                if not in_flush:
                    fail(line_no, 'FLUSH_END 缺少 FLUSH_START')
                in_flush = False
            continue
        code = executable(raw)
        if not code:
            continue
        command = code.split()[0].upper()
        args = {key.upper(): float(value) for key, value in PARAMETERS.findall(code[len(command):])}
        if re.fullmatch(r'T\d+', command):
            tool = int(command[1:])
            if tool == 1000:
                continue  # 官方单喷嘴虚拟选料保留当前材料。
            if in_flush:
                fail(line_no, 'FLUSH 块中发生选料，冲刷归属不可信')
            if tool == 255:
                material, current = None, None
            elif 0 <= tool < len(filament_types):
                selected = tool + 1
                if material is not None and selected != material:
                    current = {'line': line_no, 'from_material': material,
                               'to_material': selected, 'flush_blocks': 0,
                               'positive_e_mm': 0.,
                               'different_material_types': filament_types[material - 1] != filament_types[tool]}
                    changes.append(current)
                material = selected
            else:
                fail(line_no, f'未知选料 T{tool}，不能确认冲刷归属')
                material, current = None, None
        elif command in ('M82', 'M83'):
            relative_e = command == 'M83'
        elif command == 'G92' and 'E' in args:
            e_position = args['E']
        if command not in ('G0', 'G1', 'G2', 'G3') or 'E' not in args:
            continue
        delta_e = args['E'] if relative_e else args['E'] - e_position
        e_position = e_position + args['E'] if relative_e else args['E']
        if in_flush and current is not None and delta_e > 0:
            current['positive_e_mm'] += delta_e
    if in_flush:
        fail(block_line, 'FLUSH 块缺少结束标记')
    for change in changes:
        radius = float(filament_diameters[change['to_material'] - 1]) / 2
        change['flush_volume_mm3'] = change['positive_e_mm'] * math.pi * radius * radius
        if change['different_material_types']:
            if change['flush_blocks'] == 0:
                fail(change['line'], f'料 {change["from_material"]}→{change["to_material"]} 缺少实际 FLUSH 块')
            elif change['flush_volume_mm3'] < minimum_mm3:
                fail(change['line'],
                     f'料 {change["from_material"]}→{change["to_material"]} 冲刷量不足: '
                     f'{change["flush_volume_mm3"]:.2f} mm³ < {minimum_mm3:g} mm³')
    return {'changes': changes, 'errors': errors}


def _intersects(points, rect, padding=0.):
    xmin, ymin, xmax, ymax = rect
    return (min(p[0] for p in points) - padding <= xmax and
            max(p[0] for p in points) + padding >= xmin and
            min(p[1] for p in points) - padding <= ymax and
            max(p[1] for p in points) + padding >= ymin)


def select_paths(paths, *, rect=None, z=None, features=None, model_only=False):
    """按 layer_z、类型和 XY 外接矩形筛选；保留原始路径对象。"""
    allowed = set(features) if features is not None else None
    return [path for path in paths
            if (z is None or abs(path.layer_z - z) < 1e-6)
            and (allowed is None or path.feature in allowed)
            and (not model_only or path.feature in MODEL_FEATURES)
            and (rect is None or _intersects(path.points, rect))]


def support_materials(paths):
    """每一种实际支撑路径所用材料；None 代表文件中无法确定。"""
    result = defaultdict(set)
    for path in paths:
        if path.feature in SUPPORT_FEATURES:
            result[path.feature].add(path.material)
    return {feature: sorted(materials, key=lambda value: -1 if value is None else value)
            for feature, materials in sorted(result.items())}


def _clipped_segment(start, end, rect):
    if rect is None:
        return start, end
    xmin, ymin, xmax, ymax = rect
    dx, dy = end[0] - start[0], end[1] - start[1]
    low, high = 0., 1.
    for direction, offset in ((-dx, start[0] - xmin), (dx, xmax - start[0]),
                              (-dy, start[1] - ymin), (dy, ymax - start[1])):
        if abs(direction) < 1e-12:
            if offset < 0:
                return None
            continue
        ratio = offset / direction
        if direction < 0:
            low = max(low, ratio)
        else:
            high = min(high, ratio)
        if low > high:
            return None
    return ((start[0] + low * dx, start[1] + low * dy),
            (start[0] + high * dx, start[1] + high * dy))


def _distance_squared(point, start, end):
    dx, dy = end[0] - start[0], end[1] - start[1]
    length2 = dx * dx + dy * dy
    fraction = max(0., min(1., ((point[0] - start[0]) * dx +
                              (point[1] - start[1]) * dy) / length2)) if length2 else 0.
    return ((point[0] - start[0] - fraction * dx) ** 2 +
            (point[1] - start[1] - fraction * dy) ** 2)


def coverage_report(paths, *, z, rect=None, sample_step=.1, features=None,
                    max_uncovered_points=200):
    """在候选矩形内采样当前模型中心，查询前一打印层名义挤出覆盖。

    前层只包括模型与 Support/Support interface/Support transition；不把
    Custom、Prime tower、brim、旅行或无 XY 回抽恢复当成承托。
    """
    if sample_step <= 0:
        raise ValueError('sample_step 必须大于零')
    if rect is not None and (len(rect) != 4 or rect[0] > rect[2] or rect[1] > rect[3]):
        raise ValueError('rect 应为 xmin,ymin,xmax,ymax')
    layers = sorted({path.layer_z for path in paths
                     if path.feature in MODEL_FEATURES or path.feature in SUPPORT_FEATURES})
    previous = [height for height in layers if height < z - 1e-6]
    prior_z = previous[-1] if previous else None
    prior = [path for path in paths if prior_z is not None and abs(path.layer_z - prior_z) < 1e-6
             and (path.feature in MODEL_FEATURES or path.feature in SUPPORT_FEATURES)
             and (rect is None or _intersects(path.points, rect, (path.width or 0.) / 2))]
    current = select_paths(paths, z=z, rect=rect, features=features, model_only=True)
    # 一毫米网格只用于加速查询；精确判定仍为点到折线段的名义半线宽。
    grid = defaultdict(list)
    for path in prior:
        if path.width is None or path.width <= 0:
            raise ValueError(f'第 {path.line} 行前层挤出缺少有效 LINE_WIDTH')
        radius = path.width / 2
        for start, end in zip(path.points, path.points[1:]):
            segment = (start, end, radius)
            for x in range(math.floor(min(start[0], end[0]) - radius),
                           math.floor(max(start[0], end[0]) + radius) + 1):
                for y in range(math.floor(min(start[1], end[1]) - radius),
                               math.floor(max(start[1], end[1]) + radius) + 1):
                    grid[x, y].append(segment)
    total = covered = 0
    uncovered_points = []
    lines = set()
    for path in current:
        last_sample = None
        for start, end in zip(path.points, path.points[1:]):
            clipped = _clipped_segment(start, end, rect)
            if clipped is None:
                continue
            first, last = clipped
            count = max(1, math.ceil(math.dist(first, last) / sample_step))
            for index in range(count + 1):
                fraction = index / count
                point = (first[0] + fraction * (last[0] - first[0]),
                         first[1] + fraction * (last[1] - first[1]))
                if last_sample is not None and math.dist(point, last_sample) < 1e-9:
                    continue
                last_sample = point
                total += 1
                if any(_distance_squared(point, a, b) <= radius * radius + 1e-12
                       for a, b, radius in grid[math.floor(point[0]), math.floor(point[1])]):
                    covered += 1
                else:
                    lines.add(path.line)
                    if len(uncovered_points) < max_uncovered_points:
                        uncovered_points.append({'x': round(point[0], 5), 'y': round(point[1], 5),
                                                 'line': path.line, 'feature': path.feature,
                                                 'material': path.material})
    return {'z': z, 'rect': rect, 'prior_layer_z': prior_z, 'samples': total,
            'covered': covered, 'uncovered': total - covered,
            'coverage_ratio': covered / total if total else None,
            'uncovered_lines': sorted(lines), 'uncovered_points': uncovered_points,
            'uncovered_points_truncated': total - covered > len(uncovered_points),
            'limitation': LIMITATION}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('file', type=Path)
    parser.add_argument('--plate', type=int)
    parser.add_argument('--z', type=float)
    parser.add_argument('--rect', type=float, nargs=4, metavar=('XMIN', 'YMIN', 'XMAX', 'YMAX'))
    parser.add_argument('--feature', action='append')
    parser.add_argument('--sample-step', type=float, default=.1)
    args = parser.parse_args()
    result = {}
    for name, paths in load_3mf(args.file).items():
        if args.plate is not None and name != f'Metadata/plate_{args.plate}.gcode':
            continue
        report = {'extrusion_paths': len(paths), 'support_materials': support_materials(paths)}
        if args.z is not None:
            report['coverage'] = coverage_report(paths, z=args.z, rect=args.rect,
                                                  features=args.feature, sample_step=args.sample_step)
        result[name] = report
    if not result:
        parser.error('找不到指定打印盘的切片 G-code')
    print(json.dumps({'file': str(args.file), 'plates': result, 'limitation': LIMITATION},
                     ensure_ascii=False, indent=2))


if __name__ == '__main__':
    main()
