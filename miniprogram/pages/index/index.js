const ble = require("../../utils/ble");
const fishTank = require("../../utils/fish-tank");

const ADD_FISH_COOLDOWN_MS = 6 * 60 * 60 * 1000;
const ADD_FISH_STORAGE_KEY = "af_last_add_fish_ts";
/** 发出"确认替换 / 放弃新鱼"后，等设备确认的最长时间；超时视为没生效并让用户重试 */
const SWAP_CONFIRM_TIMEOUT_MS = 3000;
/** 发现鱼群列表与设备报的鱼数对不上时，主动补要列表的最短间隔 */
const FISH_LIST_RETRY_MS = 3000;
/** 记住上次成功连接的设备（手机本地存储键名） */
const LAST_DEVICE_KEY = "pc_last_device";
/** 扫描自动停止时长：省手机电量，也避免忘记停止一直后台扫描 */
const SCAN_TIMEOUT_MS = 15000;

const DEFAULT_STATS = {
  scene: "ocean",
  fish: 0,
  food: 0,
  bubbles: 0,
  particles: 0,
  fireworks: 0,
  heapKb: 0,
  tick: 0,
  addSeq: 0,
  lastFishId: 0,
  lastFishRarity: 0,
  lastFishStage: 2,
  lastFishReplaced: false,
  kelpGrowth: true,
  kelpHeight: 0,
  fishMax: ble.DEFAULT_FISH_MAX,
  fishPending: false,
  releaseSuggest: 0,
  fishListSupported: true
};

const RARITY_GROUPS = [3, 2, 1, 0].map((r) => {
  const species = ble.FISH_SPECIES.filter((s) => s.rarity === r).map((s) => ({
    id: s.id,
    name: s.name,
    weight: s.weight,
    img: fishTank.fishImagePath(s.id, 2)
  }));
  return {
    rarity: r,
    ...ble.RARITY_META[r],
    species,
    names: species.map((s) => s.name).join(" / ")
  };
});

Page({
  data: {
    scanning: false,
    connecting: false,
    connectingId: "",
    connected: false,
    busy: false,
    addingFish: false,
    addFishRemainSec: 0,
    addFishRemainText: "",
    lastDrawResult: null,
    showDex: false,
    rarityGroups: RARITY_GROUPS,
    deviceId: "",
    deviceName: "",
    devices: [],
    // 上次连接的设备（从本地存储读出）：{ deviceId, name } 或 null
    lastDevice: null,
    errorMsg: "",
    feedCounts: [1, 3, 5],
    feedCount: 3,
    fireworkCounts: [1, 3, 5],
    fireworkCount: 1,
    kelpTrimOptions: [
      { cells: 40, label: "剪矮" },
      { cells: 60, label: "适中" },
      { cells: 85, label: "留高" }
    ],
    kelpTrimCells: 60,
    stats: { ...DEFAULT_STATS },
    // 我的鱼群：设备推送的鱼群列表（按入缸先后）
    fishList: [],
    // 鱼缸已满时的确认面板；null 表示没打开。
    // { newFish: 抽到的新鱼, options: 可选放生的旧鱼, selectedId: 选中的入缸序号 }
    swapSheet: null,
    // 卜卜乐园配置（与固件同步，断电记忆）
    bubuMascots: ble.BUBU_MASCOTS,
    bubuModes: ble.BUBU_MODES,
    bubuMax: ble.BUBU_MAX_COUNT,
    // 出厂默认「逐个巡演」，与固件 bubu_scene::init 的默认模式一致
    bubuMode: ble.BUBU_DEFAULT_MODE,
    bubuModeLabel: ble.getBubuModeMeta(ble.BUBU_DEFAULT_MODE).label,
    bubuList: []
  },

  _deviceMap: null,
  _serviceId: "",
  _cmdCharId: "",
  _stateCharId: "",
  _writeNoResp: false,
  _adapterReady: false,
  _lastActionTs: 0,
  _cooldownTimer: null,
  _addFishTimeout: null,
  _pendingAddFish: false,
  _pendingAddFishSeq: 0,
  // 连接后是否收到过至少一包设备状态：没收到前 addSeq 基线不可信，不让抽鱼
  _gotState: false,
  // 已经为哪一次抽鱼（addSeq）弹过"满缸确认"面板，避免周期推送反复弹
  _promptedSwapSeq: -1,
  // 已发给设备、还在等确认的替换/放弃操作：{ newFish, victim } 或 { dropped, newFish }
  _swapExpectation: null,
  _swapTimeout: null,
  _fishListRequestedAt: 0,
  _bubuRequestedAt: 0,
  _bubuSupported: false,
  _sceneSwitchTimer: null,
  // BLE 串行发送队列：同一时刻只执行一条 writeBLECharacteristicValue，
  // complete 后自动发下一条，彻底消除并发写导致的失败与按钮闪烁
  _cmdQueue: [],
  _cmdSending: false,
  // 15 秒扫描自动停止定时器
  _scanTimer: null,

  onLoad() {
    this._deviceMap = {};
    this._bindBleListeners();
    this._loadLastDevice();
    this._syncAddFishCooldown();
    this._cooldownTimer = setInterval(() => this._syncAddFishCooldown(), 1000);
  },

  onShow() {
    this._syncAddFishCooldown();
  },

  onUnload() {
    if (this._cooldownTimer) {
      clearInterval(this._cooldownTimer);
      this._cooldownTimer = null;
    }
    this._clearAddFishPending();
    this._clearSwapTimeout();
    this._clearScanTimer();
    this._cmdQueue = [];
    this._cmdSending = false;
    this.stopScan();
    if (this.data.connected && this.data.deviceId) {
      wx.closeBLEConnection({ deviceId: this.data.deviceId });
    }
    wx.closeBluetoothAdapter();
  },

  /** 读取上次连接的设备记录（损坏/缺字段时静默忽略） */
  _loadLastDevice() {
    try {
      const saved = wx.getStorageSync(LAST_DEVICE_KEY);
      if (saved && saved.deviceId && saved.name) {
        this.setData({ lastDevice: { deviceId: saved.deviceId, name: saved.name } });
      }
    } catch (e) {
      // 本地存储不可用时忽略，走正常扫描流程
    }
  },

  /** 成功连接后记住设备，供下次一键重连 */
  _saveLastDevice(deviceId, name) {
    try {
      wx.setStorageSync(LAST_DEVICE_KEY, { deviceId, name });
      this.setData({ lastDevice: { deviceId, name } });
    } catch (e) {
      // 存储失败不影响连接流程
    }
  },

  _clearScanTimer() {
    if (this._scanTimer) {
      clearTimeout(this._scanTimer);
      this._scanTimer = null;
    }
  },

  _syncAddFishCooldown() {
    let lastTs = 0;
    try {
      lastTs = Number(wx.getStorageSync(ADD_FISH_STORAGE_KEY)) || 0;
    } catch (e) {
      lastTs = 0;
    }
    const now = Date.now();
    // 兼容设备本地时间被往前调整的情况
    if (lastTs > now) {
      lastTs = 0;
    }
    const remainMs = Math.max(0, lastTs + ADD_FISH_COOLDOWN_MS - now);
    const remainSec = Math.ceil(remainMs / 1000);
    if (remainSec !== this.data.addFishRemainSec) {
      this.setData({
        addFishRemainSec: remainSec,
        addFishRemainText: remainSec > 0 ? ble.formatCooldown(remainSec) : ""
      });
    }
  },

  _clearAddFishPending() {
    this._pendingAddFish = false;
    if (this._addFishTimeout) {
      clearTimeout(this._addFishTimeout);
      this._addFishTimeout = null;
    }
    if (this.data.addingFish) {
      this.setData({ addingFish: false });
    }
  },

  /** 抽鱼结果已确认：冷却从这一刻开始算（新鱼直接入缸、或满缸等待确认，都算用掉了这次机会） */
  _consumeAddFishCooldown() {
    this._clearAddFishPending();
    try {
      wx.setStorageSync(ADD_FISH_STORAGE_KEY, Date.now());
    } catch (e) {
      // ignore storage error
    }
    this._syncAddFishCooldown();
  },

  /** 新鱼直接入缸：更新抽卡结果卡片并提示 */
  _showDrawResult(result) {
    this.setData({ lastDrawResult: result });
    wx.showToast({
      title: `获得 [${result.rarityCode}] ${result.name}`,
      icon: "none",
      duration: 2200
    });
  },

  /* ---------- 设备推送的两种消息：鱼群列表 / 状态 ---------- */

  _applyFishList(entries) {
    const fishList = fishTank.buildFishList(entries);
    // 确认面板开着时列表才到（或变了）：用最新名单刷新候选项，尽量保留用户已选中的那条
    const sheetPatch = this.data.swapSheet
      ? { swapSheet: fishTank.buildSwapSheet(this.data.stats, fishList, this.data.swapSheet.selectedId) }
      : {};
    this.setData({ fishList, ...sheetPatch });
  },

  _applyBubuState(bubu) {
    if (!bubu) return;
    this._bubuSupported = true;
    const mode = Number(bubu.mode) || 0;
    // BUBU_MODES 是展示顺序（逐个巡演在最前），必须按 mode 数值查找元数据
    const modeItem = ble.getBubuModeMeta(mode);
    const bubuList = (bubu.list || []).map((k) => {
      const meta = ble.getBubuMeta(k);
      return { kind: meta.kind, name: meta.name, color: meta.color, img: meta.img };
    });
    this.setData({
      bubuMode: mode,
      bubuModeLabel: modeItem.label,
      bubuList
    });
  },

  _applyState(state) {
    // 收到过至少一包状态之后，stats.addSeq 才是可信的抽鱼基线（见 onAddRandomFish）
    this._gotState = true;
    if (this._sceneSwitchTimer && state.scene === "bubu") {
      clearTimeout(this._sceneSwitchTimer);
      this._sceneSwitchTimer = null;
    }
    const drawConfirmed = this._pendingAddFish && state.addSeq > this._pendingAddFishSeq;
    this.setData({ stats: state });
    if (drawConfirmed) {
      this._consumeAddFishCooldown();
    }

    // 列表条数和设备报的鱼数对不上（多半是漏收了推送）：限频补要一次列表。
    // 放在弹面板之前做，免得被下面的提前 return 跳过；
    // 旧固件的状态里没有 fm 字段、也不认识 fish 指令，就不白费力气了
    if (state.fishListSupported !== false && this.data.fishList.length !== state.fish) {
      const now = Date.now();
      if (now - this._fishListRequestedAt >= FISH_LIST_RETRY_MS) {
        this._fishListRequestedAt = now;
        this._writeCmd(ble.buildFishListCmd(), "");
      }
    }

    if (state.scene === "bubu" && this.data.bubuList.length === 0) {
      const now = Date.now();
      if (now - this._bubuRequestedAt >= FISH_LIST_RETRY_MS) {
        this._bubuRequestedAt = now;
        this._writeCmd(ble.buildBubuQueryCmd(), "");
      }
    }

    // 鱼缸已满、有一条新鱼等用户确认放生谁：弹出确认面板（同一次抽鱼只弹一次）
    if (fishTank.needsSwapPrompt(state, this._promptedSwapSeq)) {
      this._promptedSwapSeq = Number(state.addSeq);
      this._clearAddFishPending();
      this._clearSwapTimeout();
      this._swapExpectation = null;
      this.setData({ swapSheet: fishTank.buildSwapSheet(state, this.data.fishList, 0) });
      return;
    }

    // 面板开着，但设备上的待确认新鱼已经不在了（例如有人在串口上 dropfish / reset）：
    // 静默关掉面板，别让用户对着一条已经不存在的鱼做选择
    if (this.data.swapSheet && !state.fishPending && !this._swapExpectation) {
      this.setData({ swapSheet: null });
    }

    // 之前发出的"确认替换 / 放弃新鱼"已被设备执行（判定见 _swapDone）；
    // 没执行时不要动抽卡结果，走超时逻辑
    if (this._swapExpectation && this._swapDone(state)) {
      this._finishSwap();
    } else if (drawConfirmed) {
      this._showDrawResult(fishTank.buildDrawResult(state));
    }
  },

  /**
   * 设备是否已经把"当前等待中的替换/放弃"做完（可以安全结算）。
   * 放弃是幂等的：pending 一消失就算数；
   * 替换还要求设备把"已替换"标记(rp)置上 —— 单看 pd=0 会把
   * "pending 被串口等别的途径清掉"误判成替换成功。
   */
  _swapDone(state) {
    const expectation = this._swapExpectation;
    if (!expectation || state.fishPending) return false;
    return expectation.dropped || state.lastFishReplaced === true;
  },

  /* ---------- 鱼缸已满：请用户确认放生谁 ---------- */

  onSwapPick(e) {
    const id = Number(e.currentTarget.dataset.id);
    const sheet = this.data.swapSheet;
    if (!sheet || !(id > 0) || id === sheet.selectedId) return;
    this.setData({ swapSheet: { ...sheet, selectedId: id } });
  },

  onSwapConfirm() {
    const sheet = this.data.swapSheet;
    if (!sheet || this.data.busy) return;
    const victim = sheet.options.find((fish) => fish.id === sheet.selectedId);
    if (!victim) {
      wx.showToast({ title: "鱼群还没读取到，请稍候", icon: "none" });
      return;
    }
    this._swapExpectation = { newFish: sheet.newFish, victim };
    this.setData({ swapSheet: null });
    this._armSwapTimeout();
    // 满缸替换是关键操作：锁 UI 防连点，等这条指令真正发完再放行
    this._enqueueCmd(ble.buildFishSwapCmd(victim.id), { lockUi: true });
  },

  onSwapCancel() {
    const sheet = this.data.swapSheet;
    if (!sheet || this.data.busy) return;
    this._swapExpectation = { dropped: true, newFish: sheet.newFish };
    this.setData({ swapSheet: null });
    this._armSwapTimeout();
    this._enqueueCmd(ble.buildFishDropCmd(), { lockUi: true });
  },

  _armSwapTimeout() {
    this._clearSwapTimeout();
    this._swapTimeout = setTimeout(() => this._onSwapTimeout(), SWAP_CONFIRM_TIMEOUT_MS);
  },

  _clearSwapTimeout() {
    if (this._swapTimeout) {
      clearTimeout(this._swapTimeout);
      this._swapTimeout = null;
    }
  },

  _finishSwap() {
    const expectation = this._swapExpectation;
    this._swapExpectation = null;
    this._clearSwapTimeout();
    if (!expectation) return;
    if (expectation.dropped) {
      wx.showToast({ title: `已放弃 ${expectation.newFish.name}`, icon: "none" });
      return;
    }
    const result = fishTank.buildSwapResult(expectation.newFish, expectation.victim);
    this.setData({ lastDrawResult: result });
    wx.showToast({
      title: `${result.name} 已入缸，放生了 ${result.replacedName}`,
      icon: "none",
      duration: 2600
    });
  },

  /** 设备没在超时内回话：可能是回包只是迟到，也可能真的没执行，按设备当前状态分辨 */
  _onSwapTimeout() {
    this._swapTimeout = null;
    if (!this._swapExpectation) return;
    if (this._swapDone(this.data.stats)) {
      // 设备其实已经处理完（回包迟到）：直接结算，别让用户白选一遍
      this._finishSwap();
      return;
    }
    this._swapExpectation = null;
    if (!this.data.stats.fishPending) {
      // 设备上的待确认新鱼已经不在、替换也没有发生（比如有人在串口上动了鱼缸）
      wx.showToast({ title: "设备上的待确认新鱼已不在，请重新抽一条", icon: "none", duration: 2000 });
      return;
    }
    // 设备上确实还有没处理完的新鱼（多半是选中的鱼不存在）：重新弹面板让用户再选
    wx.showToast({ title: "设备未确认，请重试", icon: "none", duration: 1800 });
    this._promptedSwapSeq = Number(this.data.stats.addSeq);
    this.setData({ swapSheet: fishTank.buildSwapSheet(this.data.stats, this.data.fishList, 0) });
  },

  _bindBleListeners() {
    wx.onBluetoothDeviceFound((res) => {
      if (!res || !res.devices) return;
      let changed = false;
      for (let i = 0; i < res.devices.length; i++) {
        const d = res.devices[i];
        if (!ble.isPrismDevice(d)) continue;
        const displayName = d.name || d.localName || "Prism-Cube";
        this._deviceMap[d.deviceId] = {
          deviceId: d.deviceId,
          displayName,
          rssi: d.RSSI,
          level: ble.rssiToLevel(d.RSSI)
        };
        changed = true;
      }
      if (changed) {
        const lastId = this.data.lastDevice ? this.data.lastDevice.deviceId : "";
        // 上次连接过的设备置顶标注，其余按信号强度降序
        const list = Object.values(this._deviceMap)
          .map((d) => ({ ...d, last: lastId !== "" && d.deviceId === lastId }))
          .sort((a, b) => {
            if (a.last !== b.last) return a.last ? -1 : 1;
            return b.rssi - a.rssi;
          });
        this.setData({ devices: list });
      }
    });

    wx.onBLEConnectionStateChange((res) => {
      if (res.deviceId === this.data.deviceId && !res.connected) {
        this._resetConnection("设备连接已断开");
      }
    });

    wx.onBLECharacteristicValueChange((res) => {
      if (ble.normalizeUuid(res.characteristicId) !== ble.STATE_CHAR_UUID) return;
      // 设备用同一个特征推两种消息：鱼群列表（名单变化时）和状态（周期 + 命令后）
      const msg = ble.parseBleMessage(res.value);
      if (!msg) return;
      if (msg.kind === "fish_list") {
        this._applyFishList(msg.fish);
      } else if (msg.kind === "bubu") {
        this._applyBubuState(msg.bubu);
      } else {
        this._applyState(msg.state);
      }
    });
  },

  _ensureAdapter() {
    return new Promise((resolve, reject) => {
      if (this._adapterReady) {
        resolve();
        return;
      }
      wx.openBluetoothAdapter({
        success: () => {
          this._adapterReady = true;
          resolve();
        },
        fail: (err) => {
          this._adapterReady = false;
          reject(this._formatBleError(err, "无法开启手机蓝牙，请检查蓝牙开关与权限"));
        }
      });
    });
  },

  _formatBleError(err, fallback) {
    if (!err) return fallback;
    if (err.errCode === 10001) return "请先打开手机蓝牙";
    if (err.errCode === 10002) return "未找到指定设备";
    if (err.errCode === 10003) return "连接失败，请靠近设备重试";
    if (err.errCode === 10006) return "当前连接已断开";
    if (err.errCode === 10008) return "系统蓝牙异常，请重启蓝牙后重试";
    return fallback;
  },

  _resetConnection(msg) {
    this._clearAddFishPending();
    this._clearSwapTimeout();
    this._clearScanTimer();
    this._swapExpectation = null;
    this._gotState = false;
    this._bubuSupported = false;
    if (this._sceneSwitchTimer) {
      clearTimeout(this._sceneSwitchTimer);
      this._sceneSwitchTimer = null;
    }
    // 丢弃所有还在排队的 BLE 指令，避免重连后发出过期命令
    this._cmdQueue = [];
    this._cmdSending = false;
    // 重连后若设备上还有没处理完的新鱼，需要重新提示
    this._promptedSwapSeq = -1;
    this._serviceId = "";
    this._cmdCharId = "";
    this._stateCharId = "";
    this.setData({
      connected: false,
      connecting: false,
      connectingId: "",
      busy: false,
      addingFish: false,
      deviceId: "",
      deviceName: "",
      errorMsg: msg || "",
      stats: { ...DEFAULT_STATS },
      fishList: [],
      swapSheet: null,
      bubuMode: ble.BUBU_DEFAULT_MODE,
      bubuModeLabel: ble.getBubuModeMeta(ble.BUBU_DEFAULT_MODE).label,
      bubuList: []
    });
  },

  onToggleScan() {
    if (this.data.scanning) {
      this.stopScan();
    } else {
      this.startScan();
    }
  },

  startScan() {
    this.setData({ errorMsg: "" });
    this._ensureAdapter()
      .then(() => {
        this._deviceMap = {};
        this.setData({ devices: [], scanning: true });
        wx.startBluetoothDevicesDiscovery({
          allowDuplicatesKey: false,
          fail: (err) => {
            this.setData({
              scanning: false,
              errorMsg: this._formatBleError(err, "启动扫描失败，安卓手机请确认已授予位置权限")
            });
          }
        });
        // 15 秒后自动停止扫描：省手机电量，避免忘记停止后台一直扫
        this._clearScanTimer();
        this._scanTimer = setTimeout(() => {
          this._scanTimer = null;
          if (this.data.scanning) {
            this.stopScan();
            wx.showToast({ title: "扫描超时已自动停止", icon: "none", duration: 1500 });
          }
        }, SCAN_TIMEOUT_MS);
      })
      .catch((msg) => {
        this.setData({ scanning: false, errorMsg: msg });
      });
  },

  stopScan() {
    this._clearScanTimer();
    if (!this.data.scanning) return;
    wx.stopBluetoothDevicesDiscovery({
      complete: () => {
        this.setData({ scanning: false });
      }
    });
  },

  /** 一键重连上次设备（iOS 重启 App 后 deviceId 可能变化，失败时提示改用搜索） */
  onReconnectLast() {
    const last = this.data.lastDevice;
    if (!last || this.data.connecting || this.data.connected) return;
    this._connectDevice(last.deviceId, last.name);
  },

  onConnectDevice(e) {
    const deviceId = e.currentTarget.dataset.deviceId;
    const name = e.currentTarget.dataset.name || "Prism-Cube";
    if (!deviceId || this.data.connecting) return;
    this._connectDevice(deviceId, name);
  },

  _connectDevice(deviceId, name) {
    this.stopScan();
    this.setData({
      connecting: true,
      connectingId: deviceId,
      errorMsg: ""
    });

    wx.createBLEConnection({
      deviceId,
      timeout: 10000,
      success: () => {
        this.setData({ deviceId, deviceName: name });
        // Android 尝试协商大 MTU（iOS 自动协商，失败可忽略）
        if (typeof wx.setBLEMTU === "function") {
          wx.setBLEMTU({ deviceId, mtu: 200 });
        }
        // 延迟 300ms 等待 GATT 服务就绪，兼容部分安卓机型
        setTimeout(() => this._discoverGatt(deviceId), 300);
      },
      fail: (err) => {
        const base = this._formatBleError(err, "连接设备失败");
        const isLastRetry = this.data.lastDevice && this.data.lastDevice.deviceId === deviceId;
        const msg = isLastRetry
          ? `${base}；设备地址可能已更新，请点「搜索设备」重新选择`
          : base;
        this._resetConnection(msg);
      }
    });
  },

  _discoverGatt(deviceId) {
    wx.getBLEDeviceServices({
      deviceId,
      success: (res) => {
        const svc = (res.services || []).find(
          (s) => ble.normalizeUuid(s.uuid) === ble.SERVICE_UUID
        );
        if (!svc) {
          wx.closeBLEConnection({ deviceId });
          this._resetConnection("未找到 Prism-Cube 控制服务，请确认固件版本");
          return;
        }
        this._serviceId = svc.uuid;
        this._discoverChars(deviceId, svc.uuid);
      },
      fail: (err) => {
        wx.closeBLEConnection({ deviceId });
        this._resetConnection(this._formatBleError(err, "获取蓝牙服务失败"));
      }
    });
  },

  _discoverChars(deviceId, serviceId) {
    wx.getBLEDeviceCharacteristics({
      deviceId,
      serviceId,
      success: (res) => {
        const chars = res.characteristics || [];
        let cmdChar = null;
        let stateChar = null;
        for (let i = 0; i < chars.length; i++) {
          const id = ble.normalizeUuid(chars[i].uuid);
          if (id === ble.CMD_CHAR_UUID) cmdChar = chars[i];
          if (id === ble.STATE_CHAR_UUID) stateChar = chars[i];
        }
        if (!cmdChar || !stateChar) {
          wx.closeBLEConnection({ deviceId });
          this._resetConnection("设备特征值不完整，请确认固件版本");
          return;
        }
        this._cmdCharId = cmdChar.uuid;
        this._stateCharId = stateChar.uuid;
        this._writeNoResp = !(cmdChar.properties && cmdChar.properties.write);

        // GATT 全部就绪才算"记住这台设备"，下次打开小程序可一键重连
        this._saveLastDevice(deviceId, this.data.deviceName);

        this.setData({
          connected: true,
          connecting: false,
          connectingId: "",
          errorMsg: ""
        });

        wx.notifyBLECharacteristicValueChange({
          deviceId,
          serviceId,
          characteristicId: stateChar.uuid,
          state: true,
          success: () => {
            // 订阅成功后设备会自动推"鱼群列表 + 状态"，这里再补要一次作为兜底
            this.onRefreshStatus();
          },
          fail: () => {
            // 订阅失败时仍主动读一次当前状态
            wx.readBLECharacteristicValue({
              deviceId,
              serviceId,
              characteristicId: stateChar.uuid
            });
          }
        });
      },
      fail: (err) => {
        wx.closeBLEConnection({ deviceId });
        this._resetConnection(this._formatBleError(err, "获取蓝牙特征值失败"));
      }
    });
  },

  /**
   * 串行发送一条 BLE 指令（旧接口，保持调用点不变）。
   * 内部走 FIFO 队列串行调度，彻底消除并发写导致的失败与按钮闪烁。
   */
  _writeCmd(buffer, successToast) {
    this._enqueueCmd(buffer, { toast: successToast });
  },

  /**
   * 把一条指令追加到发送队列尾部。
   * @param {ArrayBuffer} buffer 指令内容
   * @param {Object} opts
   *   - toast: 发送成功后的提示文案（可选）
   *   - lockUi: true 时置 busy 防连点（仅关键操作如替换确认使用；
   *     普通切换/查询不锁 UI，避免整页按钮闪灰）
   *   - onFail: 发送失败回调（可选）
   */
  _enqueueCmd(buffer, opts) {
    const options = opts || {};
    if (!this.data.connected || !this._cmdCharId) return;
    this.setData({ errorMsg: "" });
    if (options.lockUi) {
      this.setData({ busy: true });
    }
    this._cmdQueue.push({
      buffer,
      toast: options.toast || "",
      lockUi: !!options.lockUi,
      onFail: options.onFail || null
    });
    this._pumpCmdQueue();
  },

  /** 队列泵：空闲时取队头指令发送，complete 后自动发下一条 */
  _pumpCmdQueue() {
    if (this._cmdSending) return;
    const item = this._cmdQueue.shift();
    if (!item) return;
    this._cmdSending = true;
    wx.writeBLECharacteristicValue({
      deviceId: this.data.deviceId,
      serviceId: this._serviceId,
      characteristicId: this._cmdCharId,
      value: item.buffer,
      writeType: this._writeNoResp ? "writeNoResponse" : "write",
      success: () => {
        if (item.toast) {
          wx.showToast({ title: item.toast, icon: "none", duration: 1000 });
        }
      },
      fail: (err) => {
        this.setData({ errorMsg: this._formatBleError(err, "发送指令失败") });
        if (item.onFail) {
          item.onFail(err);
        }
      },
      complete: () => {
        this._cmdSending = false;
        // 锁 UI 的指令发完后：若队列里还有锁 UI 的指令则保持 busy，否则放行
        if (item.lockUi) {
          const stillLocked = this._cmdQueue.some((q) => q.lockUi);
          if (!stillLocked && this.data.busy) {
            this.setData({ busy: false });
          }
        }
        this._pumpCmdQueue();
      }
    });
  },

  onSwitchScene(e) {
    const scene = e.currentTarget.dataset.scene;
    if (!scene || this.data.stats.scene === scene || this.data.busy) return;
    if (this._sceneSwitchTimer) {
      clearTimeout(this._sceneSwitchTimer);
      this._sceneSwitchTimer = null;
    }
    if (scene === "bubu") {
      this._sceneSwitchTimer = setTimeout(() => {
        this._sceneSwitchTimer = null;
        if (this.data.connected && this.data.stats.scene !== "bubu") {
          wx.showToast({
            title: this._bubuSupported ? "切换超时，请重试" : "设备固件未更新，请重新烧录最新固件",
            icon: "none",
            duration: 2400
          });
        }
      }, 1800);
    }
    // 发送后等待设备 Notify 回传真实场景状态，避免命令未生效时误显示成功
    this._writeCmd(ble.buildSceneCmd(scene), "");
  },

  onSelectFeedCount(e) {
    const count = Number(e.currentTarget.dataset.count) || 3;
    this.setData({ feedCount: count });
  },

  onFeed() {
    if (this.data.stats.scene !== "ocean" || this.data.busy) return;
    const now = Date.now();
    if (now - this._lastActionTs < 200) return;
    this._lastActionTs = now;
    this._writeCmd(ble.buildFeedCmd(this.data.feedCount), `已投喂 ${this.data.feedCount} 粒`);
  },

  onSelectFireworkCount(e) {
    const count = Number(e.currentTarget.dataset.count) || 1;
    this.setData({ fireworkCount: count });
  },

  onSelectKelpTrim(e) {
    const cells = Number(e.currentTarget.dataset.cells) || 60;
    this.setData({ kelpTrimCells: cells });
  },

  onTrimKelp() {
    if (this.data.stats.scene !== "ocean" || this.data.busy) return;
    const now = Date.now();
    if (now - this._lastActionTs < 200) return;
    this._lastActionTs = now;
    this._writeCmd(ble.buildKelpTrimCmd(this.data.kelpTrimCells), `已修剪到 ${this.data.kelpTrimCells} 格`);
  },

  onToggleKelpGrowth() {
    if (this.data.busy) return;
    const now = Date.now();
    if (now - this._lastActionTs < 200) return;
    this._lastActionTs = now;
    const next = !this.data.stats.kelpGrowth;
    // 开关的真实状态以设备 Notify 回传的 kg 为准，这里只做乐观提示
    this._writeCmd(ble.buildKelpGrowthCmd(next), next ? "水草生长已开启" : "水草生长已停");
  },

  onLaunchFirework() {
    if (this.data.busy) return;
    const now = Date.now();
    if (now - this._lastActionTs < 200) return;
    this._lastActionTs = now;
    this._writeCmd(ble.buildFireworkCmd(this.data.fireworkCount), `发射 ${this.data.fireworkCount} 发烟花`);
  },

  onAddRandomFish() {
    if (this.data.stats.scene !== "ocean" || this.data.busy || this.data.addingFish) return;
    this._syncAddFishCooldown();
    if (this.data.addFishRemainSec > 0) {
      wx.showToast({
        title: `冷却中，剩余 ${this.data.addFishRemainText}`,
        icon: "none",
        duration: 1500
      });
      return;
    }
    if (!this.data.connected || !this._cmdCharId) return;

    // 刚连上、还没收到过设备的状态就先别抽：基线 addSeq 还是 0，
    // 设备回的首包状态（带着上一次抽鱼的序号和结果）会被误当成这次的确认
    if (!this._gotState) {
      wx.showToast({ title: "正在同步设备状态，请稍候", icon: "none", duration: 1200 });
      this._writeCmd(ble.buildStatusCmd(), "");
      return;
    }

    this._pendingAddFish = true;
    this._pendingAddFishSeq = Number(this.data.stats.addSeq) || 0;
    this.setData({ addingFish: true, errorMsg: "" });

    this._addFishTimeout = setTimeout(() => {
      if (this._pendingAddFish) {
        this._clearAddFishPending();
        this.setData({ errorMsg: "未收到设备加鱼确认，请检查固件版本或靠近重试" });
      }
    }, 4000);

    wx.writeBLECharacteristicValue({
      deviceId: this.data.deviceId,
      serviceId: this._serviceId,
      characteristicId: this._cmdCharId,
      value: ble.buildAddFishCmd(),
      writeType: this._writeNoResp ? "writeNoResponse" : "write",
      fail: (err) => {
        this._clearAddFishPending();
        this.setData({ errorMsg: this._formatBleError(err, "发送加鱼指令失败") });
      }
    });
  },

  onBubuAdd(e) {
    if (this.data.busy) return;
    if (this.data.bubuList.length >= this.data.bubuMax) {
      wx.showToast({ title: `最多添加 ${this.data.bubuMax} 位吉祥物`, icon: "none" });
      return;
    }
    const kind = Number(e.currentTarget.dataset.kind);
    const meta = ble.getBubuMeta(kind);
    this._writeCmd(ble.buildBubuAddCmd(kind), `已添加 ${meta.name}`);
  },

  onBubuDel(e) {
    if (this.data.busy) return;
    if (this.data.bubuList.length <= 1) {
      wx.showToast({ title: "舞台至少保留 1 位吉祥物", icon: "none" });
      return;
    }
    const idx = Number(e.currentTarget.dataset.idx);
    if (!(idx >= 0 && idx < this.data.bubuList.length)) return;
    const item = this.data.bubuList[idx];
    this._writeCmd(ble.buildBubuDelCmd(idx), `已移除 ${item.name}`);
  },

  onBubuReset() {
    if (this.data.busy) return;
    this._writeCmd(ble.buildBubuResetCmd(), "已恢复 5 位全家福");
  },

  onBubuSelectMode(e) {
    const mode = Number(e.currentTarget.dataset.mode);
    if (!(mode >= 0 && mode <= 4) || mode === this.data.bubuMode) return;
    // 乐观 UI：点击立即高亮 + 更新标签（手感零延迟），
    // 随后由设备 {"bb":...} Notify 回传真实模式校准（一致则画面无变化）
    const modeItem = ble.getBubuModeMeta(mode);
    this.setData({ bubuMode: mode, bubuModeLabel: modeItem.label });
    this._enqueueCmd(ble.buildBubuModeCmd(mode), { toast: `动作切换：${modeItem.label}` });
  },

  onBubuTrigger(e) {
    if (this.data.busy) return;
    const now = Date.now();
    if (now - this._lastActionTs < 250) return;
    this._lastActionTs = now;
    const act = Number(e.currentTarget.dataset.act) || 3;
    const tip = act === 2 ? "荧光棒挥起来！" : "一起蹦蹦跳跳！";
    this._writeCmd(ble.buildBubuActCmd(act), tip);
  },

  onToggleDex() {
    this.setData({ showDex: !this.data.showDex });
  },

  onRefreshStatus() {
    // 三条查询按顺序入队串行发送（complete 后自动发下一条），
    // 不再用脆弱的 setTimeout 延时猜测
    this._enqueueCmd(ble.buildStatusCmd(), {});
    this._enqueueCmd(ble.buildFishListCmd(), {});
    this._enqueueCmd(ble.buildBubuQueryCmd(), {});
  },

  onDisconnect() {
    const deviceId = this.data.deviceId;
    if (deviceId) {
      wx.closeBLEConnection({
        deviceId,
        complete: () => this._resetConnection("")
      });
    } else {
      this._resetConnection("");
    }
  }
});
