#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Cyber Tank Companion (Windows / macOS)

赛博鱼缸 × 小智 桌面伴侣：设备发现、实时画面镜像、小智对话控制、
鱼缸/时钟/媒体屏幕切换、天气城市设置、音乐/电台播放、音量亮度调节。

仅使用 Python 标准库（tkinter + urllib），无需安装第三方依赖。
用法：python cyber_tank_companion.py [设备地址，默认 cybertank.local]
"""
import base64
import json
import os
import queue
import struct
import sys
import threading
import time
import urllib.parse
import urllib.request
import zlib

try:
    import tkinter as tk
    from tkinter import ttk
except Exception as exc:  # pragma: no cover
    print("需要 tkinter（Windows 官方 Python 自带；macOS 请安装 python.org 版或 brew install python-tk）")
    raise SystemExit(1) from exc

APP_NAME = "Cyber Tank Companion"
CONFIG_PATH = os.path.join(os.path.expanduser("~"), ".cyber_tank_companion.json")
BG = "#05070d"
PANEL = "#0b1320"
LINE = "#173247"
CYAN = "#00e5ff"
PINK = "#ff2d95"
GREEN = "#39ff9a"
TEXT = "#e8fbff"
MUTED = "#7e96a5"


def load_config():
    try:
        with open(CONFIG_PATH, "r", encoding="utf-8") as fh:
            return json.load(fh)
    except Exception:
        return {}


def save_config(cfg):
    try:
        with open(CONFIG_PATH, "w", encoding="utf-8") as fh:
            json.dump(cfg, fh)
    except Exception:
        pass


def encode_png_rgb(width, height, rgb):
    """把 RGB 字节流编码成 PNG（纯标准库），供 Tk PhotoImage 显示。"""
    def chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data +
                struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))

    raw = bytearray()
    stride = width * 3
    for y in range(height):
        raw.append(0)
        raw.extend(rgb[y * stride:(y + 1) * stride])
    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 6))
    png += chunk(b"IEND", b"")
    return png


class CompanionApp:
    def __init__(self, root, host):
        self.root = root
        self.cfg = load_config()
        self.host = host or self.cfg.get("host", "cybertank.local")
        self.base = "http://" + self.host
        self.events = queue.Queue()
        self.stop_flag = threading.Event()
        self.media_catalog = {"radio": [], "music": []}
        self.media_kind = 0
        self.last_status = {}
        self.media_buttons = []
        self.vol_dragging = False
        self.bri_dragging = False
        self.preview_img = None
        self.first_status_done = False

        root.title(APP_NAME)
        root.configure(bg=BG)
        root.geometry("900x620")
        root.minsize(860, 600)
        self._build_style()
        self._build_ui()
        root.protocol("WM_DELETE_WINDOW", self.on_close)

        self.worker = threading.Thread(target=self._worker_loop, daemon=True)
        self.worker.start()
        self.root.after(80, self._drain_events)

    # ------------------------------------------------------------------ UI
    def _build_style(self):
        style = ttk.Style()
        try:
            style.theme_use("clam")
        except Exception:
            pass
        style.configure("Dark.TFrame", background=BG)
        style.configure("Panel.TFrame", background=PANEL)
        style.configure("TLabel", background=PANEL, foreground=TEXT, font=("Segoe UI", 10))
        style.configure("Muted.TLabel", background=PANEL, foreground=MUTED, font=("Segoe UI", 9))
        style.configure("Title.TLabel", background=BG, foreground=CYAN, font=("Segoe UI", 16, "bold"))
        style.configure("Sub.TLabel", background=BG, foreground=PINK, font=("Segoe UI", 10, "bold"))
        style.configure("Neon.TButton", background="#0e2233", foreground=CYAN, borderwidth=0,
                        focusthickness=0, padding=7, font=("Segoe UI", 10, "bold"))
        style.map("Neon.TButton", background=[("active", "#14344d")], foreground=[("active", TEXT)])
        style.configure("Pink.TButton", background="#2a1024", foreground="#ffc4ea", borderwidth=0,
                        focusthickness=0, padding=7, font=("Segoe UI", 10, "bold"))
        style.map("Pink.TButton", background=[("active", "#3d1735")])
        style.configure("Dark.TEntry", fieldbackground="#0a1522", foreground=TEXT, insertcolor=CYAN)
        style.configure("Dark.TCombobox", fieldbackground="#0a1522", background="#0e2233",
                        foreground=TEXT, arrowcolor=CYAN)
        style.configure("Dark.Horizontal.TScale", background=PANEL)

    def _card(self, parent, title):
        frame = ttk.Frame(parent, style="Panel.TFrame", padding=10)
        ttk.Label(frame, text=title, style="Sub.TLabel").pack(anchor="w", pady=(0, 6))
        return frame

    def _build_ui(self):
        top = ttk.Frame(self.root, style="Dark.TFrame", padding=(12, 10))
        top.pack(fill="x")
        ttk.Label(top, text="CYBER TANK × XIAOZHI", style="Title.TLabel").pack(side="left")
        ttk.Label(top, text="  COMPANION", style="Sub.TLabel").pack(side="left", padx=(4, 0))
        self.host_var = tk.StringVar(value=self.host)
        ttk.Entry(top, textvariable=self.host_var, width=22, style="Dark.TEntry").pack(side="right")
        ttk.Button(top, text="连接", style="Neon.TButton", command=self.reconnect).pack(side="right", padx=6)
        ttk.Label(top, text="设备地址", style="Muted.TLabel").pack(side="right")

        body = ttk.Frame(self.root, style="Dark.TFrame", padding=(12, 0, 12, 10))
        body.pack(fill="both", expand=True)
        left = ttk.Frame(body, style="Dark.TFrame")
        left.pack(side="left", fill="y")
        right = ttk.Frame(body, style="Dark.TFrame")
        right.pack(side="left", fill="both", expand=True, padx=(12, 0))

        # 实时画面镜像
        prev_card = self._card(left, "实时画面 240×240")
        prev_card.pack(fill="x")
        self.canvas = tk.Canvas(prev_card, width=260, height=260, bg="#000000",
                                highlightthickness=1, highlightbackground=LINE)
        self.canvas.pack()
        self.canvas_img = self.canvas.create_image(130, 130, anchor="center")
        self.preview_state = ttk.Label(prev_card, text="等待设备画面…", style="Muted.TLabel")
        self.preview_state.pack(anchor="w", pady=(4, 0))

        # 状态
        st_card = self._card(left, "设备状态")
        st_card.pack(fill="x", pady=(10, 0))
        self.lbl_state = ttk.Label(st_card, text="小智：--", style="TLabel")
        self.lbl_state.pack(anchor="w")
        self.lbl_weather = ttk.Label(st_card, text="天气：--", style="TLabel", wraplength=250)
        self.lbl_weather.pack(anchor="w", pady=(2, 0))
        self.lbl_media = ttk.Label(st_card, text="媒体：已停止", style="TLabel", wraplength=250)
        self.lbl_media.pack(anchor="w", pady=(2, 0))
        self.lbl_devinfo = ttk.Label(st_card, text="WiFi：--  ·  --", style="Muted.TLabel", wraplength=250)
        self.lbl_devinfo.pack(anchor="w", pady=(2, 0))

        # 右列：屏幕 / 小智
        row1 = ttk.Frame(right, style="Dark.TFrame")
        row1.pack(fill="x")
        screen = self._card(row1, "屏幕显示")
        screen.pack(side="left", fill="x", expand=True)
        btns = ttk.Frame(screen, style="Panel.TFrame")
        btns.pack(fill="x")
        for label, mode in (("热带鱼缸", 0), ("时间天气", 1), ("音乐电台", 2)):
            ttk.Button(btns, text=label, style="Neon.TButton",
                       command=lambda m=mode: self.api_async("/api/mode?m=%d" % m, toast="已切换")).pack(
                side="left", padx=(0, 6), expand=True, fill="x")
        ttk.Button(screen, text="投喂鱼食", style="Pink.TButton",
                   command=lambda: self.api_async("/api/feed", method="POST", toast="投喂请求已发送")).pack(
            fill="x", pady=(8, 0))

        xz = self._card(row1, "小智语音")
        xz.pack(side="left", fill="x", expand=True, padx=(10, 0))
        ttk.Button(xz, text="开始 / 停止对话", style="Pink.TButton",
                   command=lambda: self.api_async("/api/xiaozhi/toggle", method="POST", toast="已切换对话")).pack(fill="x")
        ttk.Label(xz, text="也可直接说“小智小智”唤醒", style="Muted.TLabel").pack(anchor="w", pady=(6, 0))

        # 天气
        weather = self._card(right, "天气城市")
        weather.pack(fill="x", pady=(10, 0))
        wrow = ttk.Frame(weather, style="Panel.TFrame")
        wrow.pack(fill="x")
        self.city_var = tk.StringVar()
        ttk.Entry(wrow, textvariable=self.city_var, style="Dark.TEntry").pack(side="left", fill="x", expand=True)
        ttk.Button(wrow, text="设置城市", style="Neon.TButton",
                   command=self.set_city).pack(side="left", padx=(6, 0))
        ttk.Button(wrow, text="按 IP 定位", style="Neon.TButton",
                   command=lambda: self.api_async("/api/location?mode=auto", toast="正在按 IP 定位…", timeout=30)).pack(
            side="left", padx=(6, 0))
        ttk.Label(weather, text="中文或拼音均可，如 镇江 / Zhenjiang", style="Muted.TLabel").pack(anchor="w", pady=(4, 0))

        # 音乐 / 电台
        media = self._card(right, "音乐 · 电台")
        media.pack(fill="both", expand=True, pady=(10, 0))
        mtop = ttk.Frame(media, style="Panel.TFrame")
        mtop.pack(fill="x")
        self.mk0 = ttk.Button(mtop, text="电台", style="Pink.TButton", command=lambda: self.set_media_kind(0))
        self.mk0.pack(side="left")
        self.mk1 = ttk.Button(mtop, text="音乐", style="Pink.TButton", command=lambda: self.set_media_kind(1))
        self.mk1.pack(side="left", padx=(6, 0))
        ttk.Button(mtop, text="播放所选", style="Neon.TButton", command=self.play_selected).pack(side="left", padx=(12, 0))
        ttk.Button(mtop, text="停止", style="Neon.TButton",
                   command=lambda: self.api_async("/api/media?action=stop", toast="已停止")).pack(side="right")

        self.media_list = tk.Listbox(media, height=7, bg="#081220", fg=TEXT, selectbackground="#1b4d63",
                                     selectforeground="#ffffff", highlightthickness=1,
                                     highlightbackground=LINE, activestyle="none", font=("Microsoft YaHei UI", 10))
        self.media_list.pack(fill="both", expand=True, pady=(8, 0))
        self.media_list.bind("<Double-Button-1>", lambda _e: self.play_selected())

        mrow = ttk.Frame(media, style="Panel.TFrame")
        mrow.pack(fill="x", pady=(8, 0))
        self.url_var = tk.StringVar()
        ttk.Entry(mrow, textvariable=self.url_var, style="Dark.TEntry").pack(side="left", fill="x", expand=True)
        ttk.Button(mrow, text="播放链接", style="Neon.TButton", command=self.play_url).pack(side="left", padx=(6, 0))

        # 音量 / 亮度
        av = self._card(right, "音量 · 亮度")
        av.pack(fill="x", pady=(10, 0))
        self.vol_var = tk.IntVar(value=70)
        self.bri_var = tk.IntVar(value=80)
        vrow = ttk.Frame(av, style="Panel.TFrame")
        vrow.pack(fill="x")
        ttk.Label(vrow, text="音量", style="Muted.TLabel", width=6).pack(side="left")
        self.vol_scale = ttk.Scale(vrow, from_=0, to=100, variable=self.vol_var, style="Dark.Horizontal.TScale",
                                   command=lambda _v: None)
        self.vol_scale.pack(side="left", fill="x", expand=True)
        self.vol_scale.bind("<ButtonPress-1>", lambda _e: setattr(self, "vol_dragging", True))
        self.vol_scale.bind("<ButtonRelease-1>", lambda _e: self.commit_volume())
        brow = ttk.Frame(av, style="Panel.TFrame")
        brow.pack(fill="x", pady=(6, 0))
        ttk.Label(brow, text="亮度", style="Muted.TLabel", width=6).pack(side="left")
        self.bri_scale = ttk.Scale(brow, from_=0, to=100, variable=self.bri_var, style="Dark.Horizontal.TScale",
                                   command=lambda _v: None)
        self.bri_scale.pack(side="left", fill="x", expand=True)
        self.bri_scale.bind("<ButtonPress-1>", lambda _e: setattr(self, "bri_dragging", True))
        self.bri_scale.bind("<ButtonRelease-1>", lambda _e: self.commit_brightness())

        self.status_bar = ttk.Label(self.root, text="就绪", style="Muted.TLabel", padding=(14, 4))
        self.status_bar.pack(fill="x")

    # ------------------------------------------------------------- helpers
    def set_status(self, text):
        self.status_bar.configure(text=text)

    def reconnect(self):
        host = self.host_var.get().strip() or "cybertank.local"
        self.host = host
        self.base = "http://" + host
        self.cfg["host"] = host
        save_config(self.cfg)
        self.first_status_done = False
        self.media_catalog = {"radio": [], "music": []}
        self.media_list.delete(0, "end")
        self.set_status("已切换到 %s" % self.base)
        self.fetch_catalog_async()

    def set_city(self):
        city = self.city_var.get().strip()
        if not city:
            self.set_status("请输入城市名")
            return
        path = "/api/location?mode=manual&city=" + urllib.parse.quote(city, safe="")
        self.api_async(path, toast="已设置城市：" + city, timeout=25)
        self.city_var.set("")

    def set_media_kind(self, kind):
        self.media_kind = kind
        self.render_media_list()

    def render_media_list(self):
        self.media_list.delete(0, "end")
        items = self.media_catalog.get("radio" if self.media_kind == 0 else "music", [])
        for i, it in enumerate(items):
            self.media_list.insert("end", "%d. %s  ·  %s" % (i + 1, it.get("name", "?"), it.get("desc", "")))

    def play_selected(self):
        sel = self.media_list.curselection()
        if not sel:
            self.set_status("先在列表里选择一个电台/音乐")
            return
        kind = "radio" if self.media_kind == 0 else "music"
        self.api_async("/api/media?action=play&kind=%s&index=%d" % (kind, sel[0]), toast="正在播放…")

    def play_url(self):
        url = self.url_var.get().strip()
        if not url.lower().startswith(("http://", "https://")):
            self.set_status("链接需要以 http:// 或 https:// 开头")
            return
        kind = "radio" if self.media_kind == 0 else "music"
        path = "/api/media?action=play_url&kind=%s&url=%s" % (kind, urllib.parse.quote(url, safe=""))
        self.api_async(path, toast="正在播放自定义链接…")
        self.url_var.set("")

    def commit_volume(self):
        self.vol_dragging = False
        v = int(float(self.vol_var.get()))
        self.api_async("/api/xiaozhi/volume", method="POST", body={"v": v}, toast="音量 %d" % v, quiet=True)

    def commit_brightness(self):
        self.bri_dragging = False
        v = int(float(self.bri_var.get()))
        self.api_async("/api/xiaozhi/brightness", method="POST", body={"v": v}, toast="亮度 %d" % v, quiet=True)

    def fetch_catalog_async(self):
        def run():
            try:
                data = self.http_json("/api/media?action=list")
                if data and data.get("ok"):
                    self.events.put(("catalog", data))
            except Exception:
                pass
        threading.Thread(target=run, daemon=True).start()

    def http_json(self, path, method="GET", body=None, timeout=8):
        url = self.base + path
        data = None
        headers = {"Cache-Control": "no-store"}
        if body is not None:
            data = urllib.parse.urlencode(body).encode("utf-8")
            headers["Content-Type"] = "application/x-www-form-urlencoded"
        req = urllib.request.Request(url, data=data, headers=headers, method=method)
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            return json.loads(resp.read().decode("utf-8", "replace"))

    def api_async(self, path, method="GET", body=None, toast=None, timeout=8, quiet=False):
        def run():
            try:
                res = self.http_json(path, method, body, timeout)
                ok = bool(res.get("ok", True))
                if toast:
                    self.events.put(("status", (toast if ok else "操作失败：%s" % res.get("error", "error"))))
                if not quiet or not ok:
                    self.events.put(("refresh_now", None))
            except Exception as exc:
                self.events.put(("status", "请求失败：%s" % exc))
        threading.Thread(target=run, daemon=True).start()

    # -------------------------------------------------------------- worker
    def _worker_loop(self):
        last_status = 0.0
        last_frame = 0.0
        last_catalog = 0.0
        while not self.stop_flag.is_set():
            now = time.time()
            if now - last_status > 2.0:
                last_status = now
                try:
                    st = self.http_json("/api/status", timeout=3)
                    self.events.put(("status_json", st))
                    if not self.first_status_done:
                        self.first_status_done = True
                        cat = self.http_json("/api/media?action=list", timeout=3)
                        self.events.put(("catalog", cat))
                except Exception as exc:
                    self.events.put(("offline", str(exc)))
            if now - last_frame > 0.5:
                last_frame = now
                try:
                    with urllib.request.urlopen(self.base + "/api/frame", timeout=2) as resp:
                        raw = resp.read()
                        size = int(resp.headers.get("X-Preview-Size") or "120")
                    if len(raw) == size * size * 2:
                        rgb = bytearray(size * size * 3)
                        for i in range(size * size):
                            v = raw[i * 2] | (raw[i * 2 + 1] << 8)
                            rgb[i * 3] = ((v >> 11) & 31) * 255 // 31
                            rgb[i * 3 + 1] = ((v >> 5) & 63) * 255 // 63
                            rgb[i * 3 + 2] = (v & 31) * 255 // 31
                        png = encode_png_rgb(size, size, bytes(rgb))
                        self.events.put(("frame", png))
                except Exception:
                    pass
            if now - last_catalog > 30.0:
                last_catalog = now
                try:
                    cat = self.http_json("/api/media?action=list", timeout=3)
                    self.events.put(("catalog", cat))
                except Exception:
                    pass
            time.sleep(0.15)

    # ---------------------------------------------------------- event drain
    def _drain_events(self):
        try:
            while True:
                kind, payload = self.events.get_nowait()
                if kind == "frame":
                    self.show_frame(payload)
                elif kind == "status_json":
                    self.apply_status(payload)
                elif kind == "catalog":
                    if payload and payload.get("ok"):
                        self.media_catalog = {"radio": payload.get("radio", []), "music": payload.get("music", [])}
                        self.render_media_list()
                elif kind == "status":
                    self.set_status(payload)
                elif kind == "offline":
                    self.preview_state.configure(text="离线：%s" % payload)
                elif kind == "refresh_now":
                    pass
        except queue.Empty:
            pass
        self.root.after(80, self._drain_events)

    def show_frame(self, png):
        try:
            b64 = base64.b64encode(png).decode("ascii")
            img = tk.PhotoImage(data=b64)
            self.preview_img = img
            self.canvas.itemconfigure(self.canvas_img, image=img)
            self.preview_state.configure(text="实时 · %s" % time.strftime("%H:%M:%S"))
        except Exception as exc:
            self.preview_state.configure(text="画面解码失败：%s" % exc)

    def apply_status(self, st):
        self.last_status = st
        xz = st.get("xiaozhi") or {}
        wx = st.get("weather") or {}
        wifi = st.get("wifi") or {}
        md = st.get("media") or {}
        tank = st.get("tank") or {}
        state_names = {0: "未知", 1: "启动中", 2: "配网中", 3: "待机", 4: "连接中", 5: "聆听中",
                       6: "说话中", 7: "通知中", 8: "升级中", 9: "激活中", 10: "音频测试", 11: "故障"}
        mode_names = {0: "热带鱼缸", 1: "时间天气", 2: "音乐电台"}
        self.lbl_state.configure(text="小智：%s%s" % (state_names.get(xz.get("state"), "未知"),
                                                  (" · " + xz.get("emotion", "")) if xz.get("emotion") else ""))
        if wx.get("locValid"):
            if wx.get("weatherValid"):
                self.lbl_weather.configure(text="天气：%s · %.0f°C · 湿度%d%% · 高%.0f° 低%.0f°\n地点：%s" % (
                    wx.get("weather", "--"), wx.get("temp", 0), wx.get("hum", 0),
                    wx.get("tmax", 0), wx.get("tmin", 0), wx.get("locName", "--")))
            else:
                self.lbl_weather.configure(text="天气：数据获取中…  地点：%s" % wx.get("locName", "--"))
        else:
            self.lbl_weather.configure(text="天气：等待定位…")
        active = md.get("active")
        sn = md.get("stateName", "stopped")
        sn_zh = {"playing": "播放中", "connecting": "连接中", "buffering": "缓冲中",
                 "error": "播放失败", "stopped": "已停止"}.get(sn, sn)
        if md.get("title"):
            self.lbl_media.configure(text="媒体：%s · %s%s" % (md.get("title"), sn_zh,
                                                             (" · " + md.get("subtitle")) if md.get("subtitle") else ""))
        else:
            self.lbl_media.configure(text="媒体：已停止")
        self.lbl_devinfo.configure(text="屏幕：%s%s · WiFi：%s (%s dBm)\nIP：%s · 版本 %s · 内部内存 %d KB" % (
            mode_names.get(tank.get("mode"), "--"), " · 显示中" if tank.get("shown") else "",
            wifi.get("ssid", "--"), wifi.get("rssi", "--"), wifi.get("ip", "--"),
            xz.get("version", "--"), int(st.get("heap", 0)) // 1024))
        if not self.vol_dragging and xz.get("volume") is not None:
            self.vol_var.set(int(xz.get("volume")))
        if not self.bri_dragging and xz.get("brightness") is not None:
            self.bri_var.set(int(xz.get("brightness")))

    def on_close(self):
        self.stop_flag.set()
        self.root.destroy()


def main():
    host = sys.argv[1] if len(sys.argv) > 1 else None
    root = tk.Tk()
    CompanionApp(root, host)
    root.mainloop()


if __name__ == "__main__":
    main()
