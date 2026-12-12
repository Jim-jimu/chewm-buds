# -*- coding: utf-8 -*-
"""
咀嚼数据解析与绘图脚本
功能：
1. 读取 experiment_logs 下的 各组实验数据（summary.json, chew_events.csv, imu_samples.csv）
2. 计算相邻两次检测事件的间隔时间
3. 提取 IMU 信号中的波峰与波谷
4. 绘制静态 PNG 波动图，并用背景阴影或双向箭头标注出相邻事件的间隔
5. 生成交互式网页 chew_analysis_dashboard.html，用于美观展示 各组数据
"""

import os
import json
import csv
import sys

import html
import re

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
LOGS_DIR = (os.path.abspath(sys.argv[1]) if len(sys.argv) > 1 else
            os.path.join(os.path.dirname(BASE_DIR), "server", "experiment_logs"))
EXP_DIRS = sorted(name for name in os.listdir(LOGS_DIR)
                  if re.fullmatch(r"exp_[0-9_]+", name)
                  and os.path.isdir(os.path.join(LOGS_DIR, name))) if os.path.isdir(LOGS_DIR) else []

def read_json(path):
    if not os.path.exists(path):
        return None
    with open(path, 'r', encoding='utf-8') as f:
        return json.load(f)

def read_csv(path):
    if not os.path.exists(path):
        return []
    data = []
    with open(path, 'r', encoding='utf-8') as f:
        reader = csv.DictReader(f)
        for row in reader:
            data.append(row)
    return data

def find_peaks_and_troughs(times, values, window=2):
    """
    寻找局部波峰和波谷的简易算法
    window: 左右对比的邻近样本数
    """
    peaks = []
    troughs = []
    n = len(values)
    if n < 3:
        return peaks, troughs

    for i in range(n):
        val = values[i]
        t = times[i]

        # 定义邻域范围
        start = max(0, i - window)
        end = min(n, i + window + 1)

        is_peak = True
        is_trough = True

        for j in range(start, end):
            if j == i:
                continue
            if values[j] >= val:
                is_peak = False
            if values[j] <= val:
                is_trough = False

        # 设定阈值避免噪声引起的微小起伏
        # mag通常在0.1左右，运动时会变大
        if is_peak and val > 0.15:
            peaks.append({"x": t, "y": val, "index": i})
        if is_trough and val < 0.8:
            troughs.append({"x": t, "y": val, "index": i})

    return peaks, troughs

def process_experiment_data():
    all_data = {}

    print(f"开始解析 {len(EXP_DIRS)} 组实验数据...")
    for exp in EXP_DIRS:
        exp_path = os.path.join(LOGS_DIR, exp)
        if not os.path.isdir(exp_path):
            print(f"警告：目录不存在 {exp_path}")
            continue

        summary = read_json(os.path.join(exp_path, "summary.json"))
        chews_csv = read_csv(os.path.join(exp_path, "chew_events.csv"))
        imu_csv = read_csv(os.path.join(exp_path, "imu_samples.csv"))

        if not summary or not imu_csv or summary.get("status") == "running":
            print(f"警告：{exp} 数据不完整")
            continue

        # 1. 提取IMU数据
        imu_times = []
        imu_mag = []
        imu_jerk = []
        for row in imu_csv:
            try:
                # 转换时间为秒
                t_sec = float(row["elapsed_ms"]) / 1000.0
                mag_val = float(row["mag"])
                jerk_val = float(row["jerk"])
                imu_times.append(t_sec)
                imu_mag.append(mag_val)
                imu_jerk.append(jerk_val)
            except (ValueError, KeyError):
                continue

        if not imu_times:
            continue

        # 2. 寻找IMU波峰波谷
        peaks, troughs = find_peaks_and_troughs(imu_times, imu_mag, window=2)

        # 3. 提取咀嚼事件
        chew_times = []
        for row in chews_csv:
            try:
                t_sec = float(row["elapsed_ms"]) / 1000.0
                chew_times.append(t_sec)
            except (ValueError, KeyError):
                continue

        # 确保时间是有序的
        chew_times = sorted(list(set(chew_times)))

        # 4. 计算事件间隔
        chew_intervals = []
        for i in range(1, len(chew_times)):
            start_t = chew_times[i-1]
            end_t = chew_times[i]
            duration = end_t - start_t
            chew_intervals.append({
                "index": i,
                "start": start_t,
                "end": end_t,
                "duration": duration
            })

        # 计算统计量
        total_duration = float(summary.get("durationMs", 0)) / 1000.0
        chew_count = len(chew_times)
        avg_interval = 0.0
        if chew_intervals:
            avg_interval = sum(item["duration"] for item in chew_intervals) / len(chew_intervals)

        all_data[exp] = {
            "summary": {
                "id": exp,
                "firstChewClientMs": round(chew_times[0] * 1000) if chew_times else 0,
                "lastChewClientMs": round(chew_times[-1] * 1000) if chew_times else 0,
                "startPayload": {
                    key: html.escape(str((summary.get("startPayload") or {}).get(key, "")))
                    for key in ("audioTrack", "hapticMode", "pcmGainPercent")
                },
            },
            "metrics": {
                "total_duration": total_duration,
                "chew_count": chew_count,
                "avg_interval": avg_interval,
                "min_interval": min([item["duration"] for item in chew_intervals]) if chew_intervals else 0.0,
                "max_interval": max([item["duration"] for item in chew_intervals]) if chew_intervals else 0.0,
                "chew_pace": (chew_count / (total_duration / 60.0)) if total_duration > 0 else 0.0
            },
            "imu": {
                "times": imu_times,
                "mag": imu_mag,
                "jerk": imu_jerk
            },
            "peaks": peaks,
            "troughs": troughs,
            "chews": chew_times,
            "intervals": chew_intervals
        }
        print(f"成功解析 {exp}：时长={total_duration:.1f}秒, 检测事件数={chew_count}, 平均间隔={avg_interval:.2f}秒")

    return all_data

def generate_static_plots(all_data):
    """
    尝试使用 matplotlib 绘制静态 PNG 图表
    如果未安装依赖，则跳过并友好提示。
    """
    try:
        import matplotlib.pyplot as plt
        import matplotlib.patches as patches
        # 设置支持中文的字体
        plt.rcParams['font.sans-serif'] = ['SimHei', 'Microsoft YaHei', 'DejaVu Sans']
        plt.rcParams['axes.unicode_minus'] = False
    except ImportError:
        print("\n[提示] 未检测到 matplotlib，将跳过静态 PNG 绘图。")
        print("如需生成 PNG 图表，请运行：pip install matplotlib")
        return False

    print("\n开始生成静态 PNG 波动图...")
    for exp, data in all_data.items():
        imu = data["imu"]
        chews = data["chews"]
        intervals = data["intervals"]
        peaks = data["peaks"]
        troughs = data["troughs"]

        plt.figure(figsize=(14, 7))

        # 1. 绘制 IMU 信号曲线 (mag)
        plt.plot(imu["times"], imu["mag"], color='#6366f1', label='IMU 强度 (mag)', linewidth=2)

        # 2. 标记波峰与波谷
        pk_x = [p["x"] for p in peaks]
        pk_y = [p["y"] for p in peaks]
        tr_x = [t["x"] for t in troughs]
        tr_y = [t["y"] for t in troughs]
        plt.scatter(pk_x, pk_y, color='#ec4899', marker='^', s=60, zorder=5, label='检测波峰')
        plt.scatter(tr_x, tr_y, color='#06b6d4', marker='v', s=60, zorder=5, label='检测波谷')

        # 3. 绘制咀嚼事件垂直线 (波峰)
        for idx, t_chew in enumerate(chews):
            plt.axvline(x=t_chew, color='#ef4444', linestyle='--', alpha=0.7, linewidth=1.2, zorder=3)
            # 标记咀嚼点编号
            plt.text(t_chew, max(imu["mag"]) * 1.05, f"P{idx+1}", color='#ef4444',
                     fontsize=9, ha='center', fontweight='bold')

        # 4. 标注两次咀嚼波峰的间隔 (一次咀嚼周期)
        # 用交替浅色背景来表示一次咀嚼周期
        y_max = max(imu["mag"]) * 1.1 if imu["mag"] else 2.0
        for i, item in enumerate(intervals):
            start = item["start"]
            end = item["end"]
            dur = item["duration"]

            # 交替使用浅蓝色和浅绿色背景
            bg_color = '#dbeafe' if i % 2 == 0 else '#d1fae5'
            # 绘制阴影色块
            plt.axvspan(start, end, color=bg_color, alpha=0.3, zorder=1)

            # 在色块正中上方标注“一次咀嚼”及时间间隔
            mid_x = (start + end) / 2
            # 略微错开文字高度，防止重叠
            y_pos = (max(imu["mag"]) * 0.85) if i % 2 == 0 else (max(imu["mag"]) * 0.70)
            plt.text(mid_x, y_pos, f"第{i+1}次咀嚼\n{dur:.2f}秒", color='#374151',
                     fontsize=8, ha='center', va='center',
                     bbox=dict(boxstyle='round,pad=0.2', facecolor='white', edgecolor='#9ca3af', alpha=0.8, linewidth=0.5))

        title = f"咀嚼波峰波动与时间间隔分析 - {exp}\n" \
                f"模式: {data['summary']['startPayload'].get('hapticMode', '未知')} | " \
                f"总次数: {data['metrics']['chew_count']}次 | " \
                f"平均间隔: {data['metrics']['avg_interval']:.2f}秒"
        plt.title(title, fontsize=14, fontweight='bold', pad=15)
        plt.xlabel("时间 (秒)", fontsize=12)
        plt.ylabel("IMU 运动模长 (mag)", fontsize=12)
        plt.grid(True, linestyle=':', alpha=0.6)
        plt.legend(loc='upper right')

        # 限制X轴范围
        if imu["times"]:
            plt.xlim(min(imu["times"]) - 2, max(imu["times"]) + 2)
        plt.ylim(0, y_max * 1.15)

        # 紧凑排版并保存
        plt.tight_layout()
        out_path = os.path.join(LOGS_DIR, f"{exp}_wave.png")
        plt.savefig(out_path, dpi=200)
        plt.close()
        print(f"成功保存图表: {out_path}")

    return True

def generate_interactive_dashboard(all_data):
    """
    生成一个漂亮的、交互式网页 chew_analysis_dashboard.html
    """
    html_path = os.path.join(BASE_DIR, "chew_analysis_dashboard.html")

    # 格式化数据，转换为 JSON
    js_data = json.dumps(all_data, ensure_ascii=False, indent=2).replace("<", "\\u003c")

    html_content = f"""<!DOCTYPE html>
<html lang="zh-CN">
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>Chewm Buds 咀嚼运动事件可视化仪表盘</title>
    <!-- Chart.js CDN -->
    <script src="https://cdn.jsdelivr.net/npm/chart.js@4.4.9/dist/chart.umd.min.js"></script>
    <style>
        :root {{
            --bg-color: #0b0f19;
            --card-bg: #151b2c;
            --primary: #6366f1;
            --primary-light: rgba(99, 102, 241, 0.15);
            --accent-pink: #ec4899;
            --accent-cyan: #06b6d4;
            --accent-emerald: #10b981;
            --text-color: #f1f5f9;
            --text-muted: #94a3b8;
            --border-color: #242f4c;
        }}

        * {{
            margin: 0;
            padding: 0;
            box-sizing: border-box;
        }}

        body {{
            font-family: 'Inter', -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif;
            background-color: var(--bg-color);
            color: var(--text-color);
            line-height: 1.5;
            padding: 24px;
        }}

        .container {{
            max-width: 1400px;
            margin: 0 auto;
        }}

        /* 顶部导航 */
        header {{
            display: flex;
            justify-content: space-between;
            align-items: center;
            margin-bottom: 24px;
            padding-bottom: 16px;
            border-bottom: 1px solid var(--border-color);
        }}

        .logo-area h1 {{
            font-family: 'Outfit', sans-serif;
            font-size: 26px;
            font-weight: 700;
            background: linear-gradient(135deg, #a5b4fc, #6366f1, #ec4899);
            -webkit-background-clip: text;
            -webkit-text-fill-color: transparent;
        }}

        .logo-area p {{
            font-size: 13px;
            color: var(--text-muted);
            margin-top: 4px;
        }}

        /* 切换标签页 */
        .tabs {{
            display: flex;
            gap: 12px;
            background-color: var(--card-bg);
            padding: 6px;
            border-radius: 12px;
            border: 1px solid var(--border-color);
        }}

        .tab-btn {{
            background: none;
            border: none;
            color: var(--text-muted);
            font-family: inherit;
            font-size: 14px;
            font-weight: 500;
            padding: 10px 18px;
            border-radius: 8px;
            cursor: pointer;
            transition: all 0.2s ease;
        }}

        .tab-btn:hover {{
            color: var(--text-color);
            background-color: rgba(255, 255, 255, 0.05);
        }}

        .tab-btn.active {{
            color: var(--text-color);
            background-color: var(--primary);
            box-shadow: 0 4px 12px rgba(99, 102, 241, 0.35);
        }}

        /* 信息网格 */
        .metrics-grid {{
            display: grid;
            grid-template-columns: repeat(auto-fit, minmax(200px, 1fr));
            gap: 20px;
            margin-bottom: 24px;
        }}

        .metric-card {{
            background-color: var(--card-bg);
            border: 1px solid var(--border-color);
            border-radius: 16px;
            padding: 20px;
            display: flex;
            flex-direction: column;
            justify-content: space-between;
            transition: transform 0.2s ease, border-color 0.2s ease;
        }}

        .metric-card:hover {{
            transform: translateY(-2px);
            border-color: rgba(99, 102, 241, 0.5);
        }}

        .metric-label {{
            font-size: 12px;
            font-weight: 600;
            text-transform: uppercase;
            letter-spacing: 0.05em;
            color: var(--text-muted);
            margin-bottom: 8px;
        }}

        .metric-value {{
            font-family: 'Outfit', sans-serif;
            font-size: 32px;
            font-weight: 700;
            color: var(--text-color);
        }}

        .metric-unit {{
            font-size: 14px;
            font-weight: 500;
            color: var(--text-muted);
            margin-left: 4px;
        }}

        /* 主视图布局 */
        .main-layout {{
            display: grid;
            grid-template-columns: 3fr 1fr;
            gap: 24px;
        }}

        @media (max-width: 1024px) {{
            .main-layout {{
                grid-template-columns: 1fr;
            }}
        }}

        /* 图表卡片 */
        .chart-card {{
            background-color: var(--card-bg);
            border: 1px solid var(--border-color);
            border-radius: 20px;
            padding: 24px;
            position: relative;
        }}

        .chart-header {{
            display: flex;
            justify-content: space-between;
            align-items: center;
            margin-bottom: 20px;
        }}

        .chart-title h2 {{
            font-size: 18px;
            font-weight: 600;
        }}

        .chart-legend {{
            display: flex;
            gap: 16px;
            font-size: 12px;
        }}

        .legend-item {{
            display: flex;
            align-items: center;
            gap: 6px;
        }}

        .legend-color {{
            width: 12px;
            height: 12px;
            border-radius: 3px;
        }}

        .canvas-container {{
            position: relative;
            height: 480px;
            width: 100%;
        }}

        /* 说明及细节卡片 */
        .detail-card {{
            background-color: var(--card-bg);
            border: 1px solid var(--border-color);
            border-radius: 20px;
            padding: 24px;
            display: flex;
            flex-direction: column;
            max-height: 570px;
        }}

        .detail-card h3 {{
            font-size: 16px;
            font-weight: 600;
            margin-bottom: 16px;
            padding-bottom: 10px;
            border-bottom: 1px solid var(--border-color);
        }}

        .chew-list-wrapper {{
            overflow-y: auto;
            flex-grow: 1;
            padding-right: 4px;
        }}

        /* 美化滚动条 */
        .chew-list-wrapper::-webkit-scrollbar {{
            width: 6px;
        }}
        .chew-list-wrapper::-webkit-scrollbar-track {{
            background: transparent;
        }}
        .chew-list-wrapper::-webkit-scrollbar-thumb {{
            background-color: var(--border-color);
            border-radius: 3px;
        }}

        .chew-table {{
            width: 100%;
            border-collapse: collapse;
            font-size: 13px;
        }}

        .chew-table th {{
            text-align: left;
            padding: 8px 12px;
            color: var(--text-muted);
            font-weight: 500;
            border-bottom: 1px solid var(--border-color);
        }}

        .chew-table td {{
            padding: 10px 12px;
            border-bottom: 1px solid rgba(255, 255, 255, 0.03);
        }}

        .chew-table tr:hover td {{
            background-color: rgba(255, 255, 255, 0.02);
        }}

        .badge-index {{
            display: inline-block;
            width: 22px;
            height: 22px;
            line-height: 22px;
            text-align: center;
            background-color: rgba(239, 68, 68, 0.15);
            color: #f87171;
            font-weight: bold;
            border-radius: 50%;
            font-size: 11px;
        }}

        .badge-duration {{
            font-weight: 600;
            padding: 2px 6px;
            border-radius: 4px;
        }}

        .badge-blue {{
            background-color: rgba(99, 102, 241, 0.15);
            color: #818cf8;
        }}

        .badge-green {{
            background-color: rgba(16, 185, 129, 0.15);
            color: #34d399;
        }}

        .tips-area {{
            margin-top: 20px;
            background-color: rgba(99, 102, 241, 0.05);
            border: 1px solid var(--primary-light);
            border-radius: 12px;
            padding: 14px;
            font-size: 13px;
        }}

        .tips-title {{
            font-weight: 600;
            color: #a5b4fc;
            margin-bottom: 6px;
            display: flex;
            align-items: center;
            gap: 6px;
        }}

        /* 顶部实验配置说明 */
        .info-bar {{
            background-color: rgba(255, 255, 255, 0.02);
            border: 1px solid var(--border-color);
            border-radius: 12px;
            padding: 12px 20px;
            margin-bottom: 20px;
            font-size: 13px;
            display: flex;
            flex-wrap: wrap;
            gap: 24px;
        }}

        .info-item span {{
            color: var(--text-muted);
            margin-right: 6px;
        }}

        .info-item strong {{
            color: var(--text-color);
        }}
    </style>
</head>
<body>

<div class="container">
    <header>
        <div class="logo-area">
            <h1>Chewm Buds 咀嚼运动信号分析</h1>
            <p>基于乳突区运动传感器数据流的节律与行为量化分析系统</p>
        </div>
        <div class="tabs" id="tabs-container">
            <!-- 标签页按钮将由JS动态生成 -->
        </div>
    </header>

    <div class="info-bar" id="info-bar">
        <!-- 实验硬件及方案配置将由JS动态生成 -->
    </div>

    <!-- 统计核心指标 -->
    <div class="metrics-grid">
        <div class="metric-card">
            <div class="metric-label">总检测事件数</div>
            <div class="metric-value" id="val-count">0<span class="metric-unit">次</span></div>
        </div>
        <div class="metric-card">
            <div class="metric-label">记录时长</div>
            <div class="metric-value" id="val-duration">0<span class="metric-unit">秒</span></div>
        </div>
        <div class="metric-card">
            <div class="metric-label">平均事件间隔</div>
            <div class="metric-value" id="val-avg-interval">0.0<span class="metric-unit">秒</span></div>
        </div>
        <div class="metric-card">
            <div class="metric-label">事件频率</div>
            <div class="metric-value" id="val-pace">0.0<span class="metric-unit">次/分</span></div>
        </div>
    </div>

    <!-- 主分析区域 -->
    <div class="main-layout">
        <!-- 图表卡片 -->
        <div class="chart-card">
            <div class="chart-header">
                <div class="chart-title">
                    <h2>下颌运动信号图 (IMU mag)</h2>
                </div>
                <div class="chart-legend">
                    <div class="legend-item">
                        <div class="legend-color" style="background-color: var(--primary);"></div>
                        <span>IMU强度(mag)</span>
                    </div>
                    <div class="legend-item">
                        <div class="legend-color" style="background-color: var(--accent-pink);"></div>
                        <span>生理波峰 (咀嚼点)</span>
                    </div>
                    <div class="legend-item">
                        <div class="legend-color" style="background-color: var(--accent-cyan);"></div>
                        <span>生理波谷</span>
                    </div>
                </div>
            </div>

            <div class="canvas-container">
                <canvas id="chewChart"></canvas>
            </div>
        </div>

        <!-- 详细数据表格 -->
        <div class="detail-card">
            <h3>单次咀嚼序列详情</h3>
            <div class="chew-list-wrapper">
                <table class="chew-table">
                    <thead>
                        <tr>
                            <th>序号</th>
                            <th>时间点</th>
                            <th>时间间隔 (代表一次咀嚼)</th>
                        </tr>
                    </thead>
                    <tbody id="chew-table-body">
                        <!-- 由JS渲染 -->
                    </tbody>
                </table>
            </div>

            <div class="tips-area">
                <div class="tips-title">💡 交互提示</div>
                <div style="color: var(--text-muted); line-height: 1.4;">
                    图表中用<b>交替背景色块</b>标注了两次咀嚼事件（波峰）之间的间隔。在行为分析中，这整段阴影区间代表<b>“一次完整的嚼食动作周期”</b>。悬停在图表曲线上可以查看具体时刻的瞬时加速度数值。
                </div>
            </div>
        </div>
    </div>
</div>

<script>
    // 注入的数据
    const EXPERIMENT_DATA = {js_data};

    let activeExpId = "{next(iter(all_data))}";
    let myChart = null;

    // 自定义绘图插件：绘制垂直线与背景色块
    const chewIntervalPlugin = {{
        id: 'chewIntervalPlugin',
        beforeDraw(chart, args, options) {{
            const {{ ctx, chartArea: {{ top, bottom, left, right }}, scales: {{ x, y }} }} = chart;
            const chews = options.chews || [];

            if (chews.length === 0) return;

            ctx.save();

            // 1. 绘制交替阴影色块表示事件间隔
            for (let i = 1; i < chews.length; i++) {{
                const tStart = chews[i-1];
                const tEnd = chews[i];
                const xStart = x.getPixelForValue(tStart);
                const xEnd = x.getPixelForValue(tEnd);

                if (xStart >= left && xEnd <= right) {{
                    // 使用非常淡的靛蓝色和翠绿色交替
                    ctx.fillStyle = i % 2 === 0 ? 'rgba(99, 102, 241, 0.06)' : 'rgba(16, 185, 129, 0.06)';
                    ctx.fillRect(xStart, top, xEnd - xStart, bottom - top);

                    // 绘制区间上方的文字标注 (只在间距足够时绘制，避免挤在一起)
                    if (xEnd - xStart > 40) {{
                        ctx.fillStyle = i % 2 === 0 ? 'rgba(165, 180, 252, 0.75)' : 'rgba(110, 231, 183, 0.75)';
                        ctx.font = '500 10px Inter, sans-serif';
                        ctx.textAlign = 'center';
                        const dur = (tEnd - tStart).toFixed(2);
                        ctx.fillText(`一次咀嚼: ${{dur}}s`, (xStart + xEnd) / 2, top + 18);
                    }}
                }}
            }}

            // 2. 绘制检测到的咀嚼事件垂直红虚线
            chews.forEach((t, index) => {{
                const xPos = x.getPixelForValue(t);
                if (xPos >= left && xPos <= right) {{
                    // 绘制红线
                    ctx.strokeStyle = 'rgba(239, 68, 68, 0.6)';
                    ctx.lineWidth = 1.5;
                    ctx.setLineDash([5, 5]);
                    ctx.beginPath();
                    ctx.moveTo(xPos, top);
                    ctx.lineTo(xPos, bottom);
                    ctx.stroke();
                    ctx.setLineDash([]);

                    // 绘制顶点红色标记
                    ctx.fillStyle = 'rgba(239, 68, 68, 0.95)';
                    ctx.beginPath();
                    ctx.moveTo(xPos - 5, top);
                    ctx.lineTo(xPos + 5, top);
                    ctx.lineTo(xPos, top + 7);
                    ctx.closePath();
                    ctx.fill();

                    // 标记咀嚼点编号
                    ctx.fillStyle = '#f87171';
                    ctx.font = 'bold 9px sans-serif';
                    ctx.textAlign = 'center';
                    ctx.fillText(`P${{index+1}}`, xPos, top + 15);
                }}
            }});

            ctx.restore();
        }}
    }};

    function initTabs() {{
        const container = document.getElementById('tabs-container');
        container.innerHTML = '';
        Object.keys(EXPERIMENT_DATA).forEach((expId, idx) => {{
            const btn = document.createElement('button');
            btn.className = `tab-btn ${{expId === activeExpId ? 'active' : ''}}`;
            btn.textContent = `实验数据 ${{idx + 1}}`;
            btn.onclick = () => {{
                document.querySelectorAll('.tab-btn').forEach(b => b.classList.remove('active'));
                btn.classList.add('active');
                switchExperiment(expId);
            }};
            container.appendChild(btn);
        }});
    }}

    function switchExperiment(expId) {{
        activeExpId = expId;
        const data = EXPERIMENT_DATA[expId];

        // 渲染统计指标
        document.getElementById('val-count').innerHTML = `${{data.metrics.chew_count}}<span class="metric-unit">次</span>`;
        document.getElementById('val-duration').innerHTML = `${{data.metrics.total_duration.toFixed(0)}}<span class="metric-unit">秒</span>`;
        document.getElementById('val-avg-interval').innerHTML = `${{data.metrics.avg_interval.toFixed(2)}}<span class="metric-unit">秒</span>`;
        document.getElementById('val-pace').innerHTML = `${{data.metrics.chew_pace.toFixed(1)}}<span class="metric-unit">次/分</span>`;

        // 渲染实验基本参数配置
        const payload = data.summary.startPayload || {{}};
        const infoBar = document.getElementById('info-bar');
        infoBar.innerHTML = `
            <div class="info-item"><span>实验编号:</span><strong>${{data.summary.id}}</strong></div>
            <div class="info-item"><span>触觉引导模式:</span><strong>${{payload.hapticMode || '无'}}</strong></div>
            <div class="info-item"><span>音频遮盖曲目:</span><strong>${{payload.audioTrack || '无'}}</strong></div>
            <div class="info-item"><span>音频增益:</span><strong>${{payload.pcmGainPercent}}%</strong></div>
            <div class="info-item"><span>首末事件相对时间:</span><strong>${{ (data.summary.firstChewClientMs/1000).toFixed(1) }}s / ${{ (data.summary.lastChewClientMs/1000).toFixed(1) }}s</strong></div>
        `;

        // 渲染侧边数据表格
        const tbody = document.getElementById('chew-table-body');
        tbody.innerHTML = '';

        if (data.intervals.length === 0) {{
            tbody.innerHTML = `<tr><td colspan="3" style="text-align:center;color:var(--text-muted);">暂无事件间隔数据</td></tr>`;
        }} else {{
            data.intervals.forEach(item => {{
                const tr = document.createElement('tr');
                const badgeColor = item.index % 2 === 0 ? 'badge-blue' : 'badge-green';
                tr.innerHTML = `
                    <td><span class="badge-index">${{item.index}}</span></td>
                    <td>${{item.start.toFixed(2)}}s ➔ ${{item.end.toFixed(2)}}s</td>
                    <td><span class="badge-duration ${{badgeColor}}">${{item.duration.toFixed(2)}}秒</span></td>
                `;
                tbody.appendChild(tr);
            }});
        }}

        // 重新渲染图表
        renderChart(data);
    }}

    function renderChart(expData) {{
        const ctx = document.getElementById('chewChart').getContext('2d');

        if (myChart) {{
            myChart.destroy();
        }}

        // 构建波峰波谷散点数据，使其能够在主曲线上标出
        // 需找到对应时间的 mag 值
        const peakDataset = expData.peaks.map(p => ({{ x: p.x, y: p.y }}));
        const troughDataset = expData.troughs.map(t => ({{ x: t.x, y: t.y }}));

        // 主信号折线数据
        const signalData = expData.imu.times.map((t, idx) => ({{ x: t, y: expData.imu.mag[idx] }}));

        myChart = new Chart(ctx, {{
            type: 'line',
            data: {{
                datasets: [
                    {{
                        label: 'IMU运动信号(mag)',
                        data: signalData,
                        borderColor: '#6366f1',
                        borderWidth: 2,
                        pointRadius: 0,
                        tension: 0.15,
                        fill: false,
                        zorder: 2
                    }},
                    {{
                        label: '生理波峰',
                        data: peakDataset,
                        borderColor: '#ec4899',
                        backgroundColor: '#ec4899',
                        pointStyle: 'triangle',
                        pointRadius: 6,
                        pointHoverRadius: 8,
                        showLine: false,
                        zorder: 5
                    }},
                    {{
                        label: '生理波谷',
                        data: troughDataset,
                        borderColor: '#06b6d4',
                        backgroundColor: '#06b6d4',
                        pointStyle: 'rectRot',
                        pointRadius: 6,
                        pointHoverRadius: 8,
                        showLine: false,
                        zorder: 5
                    }}
                ]
            }},
            options: {{
                responsive: true,
                maintainAspectRatio: false,
                scales: {{
                    x: {{
                        type: 'linear',
                        title: {{
                            display: true,
                            text: '时间 (秒)',
                            color: '#94a3b8',
                            font: {{ size: 12, weight: 'medium' }}
                        }},
                        grid: {{
                            color: '#1e293b',
                            borderColor: '#242f4c'
                        }},
                        ticks: {{
                            color: '#94a3b8'
                        }}
                    }},
                    y: {{
                        title: {{
                            display: true,
                            text: '加速度模长 (mag)',
                            color: '#94a3b8',
                            font: {{ size: 12, weight: 'medium' }}
                        }},
                        grid: {{
                            color: '#1e293b',
                            borderColor: '#242f4c'
                        }},
                        ticks: {{
                            color: '#94a3b8'
                        }},
                        min: 0
                    }}
                }},
                plugins: {{
                    legend: {{
                        display: false
                    }},
                    tooltip: {{
                        backgroundColor: '#1e293b',
                        titleColor: '#f1f5f9',
                        bodyColor: '#cbd5e1',
                        borderColor: '#334155',
                        borderWidth: 1,
                        callbacks: {{
                            title: function(context) {{
                                return `时间: ${{context[0].raw.x.toFixed(2)}} 秒`;
                            }},
                            label: function(context) {{
                                return `${{context.dataset.label}}: ${{context.raw.y.toFixed(4)}}`;
                            }}
                        }}
                    }},
                    // 配置我们的自定义绘制插件
                    chewIntervalPlugin: {{
                        chews: expData.chews
                    }}
                }},
                // 注册插件
                plugins: [chewIntervalPlugin]
            }}
        }});
    }}

    // 初始化加载
    window.onload = () => {{
        initTabs();
        switchExperiment(activeExpId);
    }};
</script>
</body>
</html>
"""

    with open(html_path, 'w', encoding='utf-8') as f:
        f.write(html_content)

    print(f"成功保存交互式网页仪表盘: {html_path}")
    return True

if __name__ == "__main__":
    try:
        data = process_experiment_data()
        if not data:
            print("错误：未找到或未成功解析任何实验数据")
            print("用法: python3 analysis/process_data.py [实验记录目录]")
            sys.exit(1)

        # 生成静态 PNG 图表
        generate_static_plots(data)

        # 生成交互式网页
        generate_interactive_dashboard(data)

        print("\n所有任务执行成功！")
    except Exception as e:
        import traceback
        traceback.print_exc()
        sys.exit(1)
