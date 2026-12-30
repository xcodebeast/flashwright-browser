import React from 'react';
import { createRoot } from 'react-dom/client';
import * as echarts from 'echarts';
import ApexCharts from 'apexcharts';
import * as Plot from '@observablehq/plot';
import * as R from 'recharts';
const q = new URLSearchParams(location.search), view = q.get('view'), root = document.getElementById('root');
const days = ['Mon', 'Tue', 'Wed', 'Thu', 'Fri', 'Sat', 'Sun'], still = { isAnimationActive: false };
const cells = n => { root.style.cssText = 'display:grid;grid-template-columns:1fr 1fr;gap:16px;padding:16px'; return Array.from({ length: n }, () => root.appendChild(Object.assign(document.createElement('div'), { style: 'height:320px' }))); };
const eOptions = [
  { title: { text: 'Stacked Line' }, tooltip: {}, legend: { data: ['Email', 'Ads'] }, xAxis: { type: 'category', boundaryGap: false, data: days }, yAxis: { type: 'value' }, series: [{ name: 'Email', type: 'line', stack: 'T', data: [120, 132, 101, 134, 90, 230, 210] }, { name: 'Ads', type: 'line', stack: 'T', smooth: true, areaStyle: {}, data: [220, 182, 191, 234, 290, 330, 310] }] },
  { legend: { top: 'bottom' }, series: [{ type: 'pie', radius: ['40%', '70%'], data: [{ value: 1048, name: 'Search Engine' }, { value: 735, name: 'Direct' }, { value: 580, name: 'Email' }, { value: 484, name: 'Union Ads' }] }] },
  { xAxis: { type: 'category', data: days }, yAxis: {}, series: [{ type: 'bar', data: [120, 200, 150, 80, 70, 110, 130], showBackground: true, itemStyle: { borderRadius: [4, 4, 0, 0] }, label: { show: true, position: 'top' } }] },
  { radar: { indicator: ['Sales', 'Admin', 'IT', 'Support', 'Dev'].map(name => ({ name, max: 100 })) }, series: [{ type: 'radar', data: [{ value: [60, 73, 85, 40, 50], name: 'Budget', areaStyle: {} }, { value: [90, 50, 60, 70, 80], name: 'Spending' }] }] }];
if (view === 'echarts' || view === 'echarts-svg') cells(4).forEach((e, i) => echarts.init(e, q.has('dark') ? 'dark' : null, { renderer: view === 'echarts' ? 'canvas' : 'svg' }).setOption({ animation: false, ...eOptions[i] }));
if (view === 'apex') { const off = { animations: { enabled: false }, height: 300, toolbar: { show: true } }; const c = cells(4);
  [{ chart: { ...off, type: 'area' }, series: [{ name: 'Sales', data: [31, 40, 28, 51, 42, 109, 100] }, { name: 'Visits', data: [11, 32, 45, 32, 34, 52, 41] }], xaxis: { categories: days }, dataLabels: { enabled: false }, stroke: { curve: 'smooth' } }, { chart: { ...off, type: 'bar' }, series: [{ name: 'Net', data: [44, 55, 57, 56, 61, 58, 63] }, { name: 'Gross', data: [76, 85, 101, 98, 87, 105, 91] }], xaxis: { categories: days } }, { chart: { ...off, type: 'donut' }, series: [44, 55, 41, 17], labels: ['A', 'B', 'C', 'D'] }, { chart: { ...off, type: 'radialBar' }, series: [70], labels: ['Cricket'] }].forEach((o, i) => new ApexCharts(c[i], o).render()); }
if (view === 'plot') { const c = cells(4), data = Array.from({ length: 60 }, (_, i) => ({ x: i, y: Math.sin(i / 6) * 10 + i / 4, k: 'abc'[i % 3] }));
  c[0].append(Plot.plot({ grid: true, marks: [Plot.dot(data, { x: 'x', y: 'y', stroke: 'k' })] })); c[1].append(Plot.plot({ marks: [Plot.lineY(data, { x: 'x', y: 'y' }), Plot.ruleY([0])] })); c[2].append(Plot.plot({ marks: [Plot.barY(days.map((d, i) => ({ d, v: 10 + i * 3 })), { x: 'd', y: 'v', fill: 'steelblue', sort: { x: '-y' } }), Plot.ruleY([0])] })); c[3].append(Plot.plot({ color: { legend: true, scheme: 'YlOrRd' }, marks: [Plot.cell(data, { x: d => d.x % 10, y: d => d.x / 10 | 0, fill: 'y', inset: 0.5 })] })); }
if (view === 'recharts') { const data = days.map((name, i) => ({ name, uv: [4000, 3000, 2000, 2780, 1890, 2390, 3490][i], pv: [2400, 1398, 9800, 3908, 4800, 3800, 4300][i] }));
  createRoot(root).render(<div style={{ display: 'grid', gridTemplateColumns: '1fr 1fr', padding: 16 }}>
    <R.LineChart width={600} height={320} data={data}><R.CartesianGrid strokeDasharray="3 3" /><R.XAxis dataKey="name" /><R.YAxis /><R.Legend /><R.Line type="monotone" dataKey="pv" stroke="#8884d8" {...still} /><R.Line type="monotone" dataKey="uv" stroke="#82ca9d" {...still} /></R.LineChart>
    <R.BarChart width={600} height={320} data={data}><R.CartesianGrid strokeDasharray="3 3" /><R.XAxis dataKey="name" /><R.YAxis /><R.Legend /><R.Bar dataKey="pv" stackId="a" fill="#8884d8" {...still} /><R.Bar dataKey="uv" stackId="a" fill="#82ca9d" {...still} /></R.BarChart>
    <R.AreaChart width={600} height={320} data={data}><defs><linearGradient id="g" x1="0" y1="0" x2="0" y2="1"><stop offset="5%" stopColor="#8884d8" stopOpacity={0.8} /><stop offset="95%" stopColor="#8884d8" stopOpacity={0} /></linearGradient></defs><R.XAxis dataKey="name" /><R.YAxis /><R.Area type="monotone" dataKey="uv" stroke="#8884d8" fill="url(#g)" {...still} /></R.AreaChart>
    <R.PieChart width={600} height={320}><R.Pie data={data} dataKey="uv" cx="50%" cy="50%" outerRadius={100} fill="#8884d8" label {...still} /></R.PieChart></div>); }
