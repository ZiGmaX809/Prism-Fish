/**
 * Prism-Cube BLE 协议常量与编解码工具
 * 必须与固件 main/af_ble.c 中的 UUID 保持一致。
 * 向下兼容：同时识别旧固件的 "Prism-Fish" 广播名（UUID 未变，可直接互连）。
 */

const SERVICE_UUID = "41460001-6669-7368-626C-653030303031";
const CMD_CHAR_UUID = "41460002-6669-7368-626C-653030303031";
const STATE_CHAR_UUID = "41460003-6669-7368-626C-653030303031";
/** 兼容的广播名前缀：新固件 Prism-Cube + 旧固件 Prism-Fish */
const DEVICE_NAME_PREFIXES = ["Prism-Cube", "Prism-Fish"];

/** 鱼缸容量上限的兜底值：旧固件的状态里没有 fm 字段时使用 */
const DEFAULT_FISH_MAX = 8;
/** 卜卜乐园最多同屏吉祥物数 */
const BUBU_MAX_COUNT = 5;

/** 5 位卜卜吉祥物元数据（与固件 bubu_scene::MascotKind 一致，配色对齐表情规格表） */
const BUBU_MASCOTS = [
  { kind: 0, name: "粉卜卜", color: "#FF8CC2", img: "/images/bubu/bubu-0.png" },
  { kind: 1, name: "红卜卜", color: "#F2523A", img: "/images/bubu/bubu-1.png" },
  { kind: 2, name: "绿卜卜", color: "#0E9E52", img: "/images/bubu/bubu-2.png" },
  { kind: 3, name: "黄卜卜", color: "#F4DA1C", img: "/images/bubu/bubu-3.png" },
  { kind: 4, name: "蓝卜卜", color: "#18A6E2", img: "/images/bubu/bubu-4.png" }
];

/** 卜卜乐园动作模式（与固件 bubu_scene::ActionMode 一致；mode 数值即固件枚举值）
 *  「逐个巡演」是出厂默认模式，放在列表最前面作为通栏特色卡片展示 */
const BUBU_MODES = [
  { mode: 4, label: "逐个巡演", desc: "蹦跳进场 → 站立呼吸微表情 → 蹦跳换下位", featured: true },
  { mode: 0, label: "自动轮播", desc: "呼吸 · 摇晃 · 蹦跳自动循环" },
  { mode: 1, label: "站立呼吸", desc: "柔和微压呼吸律动" },
  { mode: 2, label: "荧光摇晃", desc: "左右摇晃 + 荧光棒同频挥舞" },
  { mode: 3, label: "蹦蹦跳跳", desc: "蓄力起跳 + 弹性落地回弹" }
];

/** 出厂默认动作模式 = 逐个巡演（与固件 bubu_scene::init 一致） */
const BUBU_DEFAULT_MODE = 4;

function getBubuMeta(kind) {
  const k = Number(kind);
  return BUBU_MASCOTS[k] || BUBU_MASCOTS[0];
}

/** 按模式数值取元数据（BUBU_MODES 是展示顺序，不能按数组下标索引） */
function getBubuModeMeta(mode) {
  const m = Number(mode);
  for (let i = 0; i < BUBU_MODES.length; i++) {
    if (BUBU_MODES[i].mode === m) {
      return BUBU_MODES[i];
    }
  }
  return BUBU_MODES[0];
}

function normalizeUuid(uuid) {
  return String(uuid || "").toUpperCase();
}

/**
 * 将 ASCII/UTF-8 字符串编码为 ArrayBuffer（兼容微信小程序，无需 TextEncoder）
 */
function stringToBuffer(str) {
  const utf8 = unescape(encodeURIComponent(str));
  const buf = new ArrayBuffer(utf8.length);
  const view = new Uint8Array(buf);
  for (let i = 0; i < utf8.length; i++) {
    view[i] = utf8.charCodeAt(i);
  }
  return buf;
}

/**
 * 将 ArrayBuffer 解码为 UTF-8 字符串（兼容微信小程序，无需 TextDecoder）
 */
function bufferToString(buf) {
  const bytes = new Uint8Array(buf);
  let bin = "";
  for (let i = 0; i < bytes.length; i++) {
    bin += String.fromCharCode(bytes[i]);
  }
  try {
    return decodeURIComponent(escape(bin));
  } catch (e) {
    return bin;
  }
}

/**
 * 判断广播设备是否属于 Prism-Cube / Prism-Fish（广播名前缀或 Service UUID 任一命中）
 */
function isPrismDevice(device) {
  const name = device.name || device.localName || "";
  for (let i = 0; i < DEVICE_NAME_PREFIXES.length; i++) {
    if (name.indexOf(DEVICE_NAME_PREFIXES[i]) === 0) {
      return true;
    }
  }
  const uuids = device.advertisServiceUUIDs || [];
  for (let i = 0; i < uuids.length; i++) {
    if (normalizeUuid(uuids[i]) === SERVICE_UUID) {
      return true;
    }
  }
  return false;
}

/** 兼容旧调用别名：外部若引用 isAsciiFishDevice 仍可正常工作 */
const isAsciiFishDevice = isPrismDevice;

const RARITY_META = {
  0: { code: "N", label: "普通", pct: "60%", cls: "rarity-n" },
  1: { code: "R", label: "稀有", pct: "25%", cls: "rarity-r" },
  2: { code: "SR", label: "史诗", pct: "11%", cls: "rarity-sr" },
  3: { code: "SSR", label: "传说", pct: "4%", cls: "rarity-ssr" }
};

const STAGE_NAMES = {
  1: "幼鱼",
  2: "成鱼",
  3: "长老"
};

/**
 * 13 种像素鱼元数据（必须与固件 components/ascii_ocean/include/ascii_ocean/types.hpp 一致，权重之和 = 100）
 */
const FISH_SPECIES = [
  { id: 0, name: "棱镜荧光鱼", rarity: 3, weight: 2 },
  { id: 11, name: "金龙鱼", rarity: 3, weight: 2 },
  { id: 8, name: "河豚", rarity: 2, weight: 3 },
  { id: 9, name: "深海灯笼鱼", rarity: 2, weight: 3 },
  { id: 10, name: "三色锦鲤", rarity: 2, weight: 3 },
  { id: 12, name: "海龟", rarity: 2, weight: 2 },
  { id: 6, name: "蓝吊鱼", rarity: 1, weight: 9 },
  { id: 4, name: "银翼飞鱼", rarity: 1, weight: 8 },
  { id: 7, name: "神仙鱼", rarity: 1, weight: 8 },
  { id: 1, name: "金鱼", rarity: 0, weight: 17 },
  { id: 5, name: "孔雀鱼", rarity: 0, weight: 16 },
  { id: 2, name: "小丑鱼", rarity: 0, weight: 14 },
  { id: 3, name: "翡翠鲈鱼", rarity: 0, weight: 13 }
];

function getFishMeta(id) {
  const numId = Number(id);
  for (let i = 0; i < FISH_SPECIES.length; i++) {
    if (FISH_SPECIES[i].id === numId) {
      return FISH_SPECIES[i];
    }
  }
  return { id: 1, name: "未知鱼", rarity: 0, weight: 0 };
}

/** 固件认识的全部物种编号（0..12），用来过滤鱼群列表里的坏数据 */
const KNOWN_SPECIES = FISH_SPECIES.map((s) => s.id);

function formatCooldown(remainSec) {
  const s = Math.max(0, Math.floor(Number(remainSec) || 0));
  const hh = String(Math.floor(s / 3600)).padStart(2, "0");
  const mm = String(Math.floor((s % 3600) / 60)).padStart(2, "0");
  const ss = String(s % 60).padStart(2, "0");
  return `${hh}:${mm}:${ss}`;
}

function toInt(value, fallback) {
  const n = Number(value);
  return Number.isFinite(n) ? n : fallback;
}

/**
 * 把固件状态 JSON 变成页面的 stats 对象。
 * 格式: {"s":0,"f":5,"fd":3,"b":8,"p":4,"fw":0,"hp":180,"tk":1234,"as":0,"lf":0,"lr":0,"ls":2,
 *        "rp":0,"kg":1,"kh":43,"fm":8,"pd":0,"rc":0}
 * kg=水草生长开关 kh=水草平均高度（格，1 格 = 2px，满 106 格）
 * fm=鱼缸容量上限(条) pd=有一条新鱼等用户确认替换谁 rc=设备建议放生的鱼的入缸序号
 * （fm/pd/rc 是新固件才有的字段，旧固件不带：fm/pd/rc 取默认值，fishListSupported=false）
 */
function parseState(obj) {
  if (!obj || typeof obj !== "object" || obj.s === undefined) {
    return null;
  }
  const scNum = Number(obj.s);
  const scene = scNum === 1 ? "xmas" : (scNum === 2 ? "bubu" : "ocean");
  return {
    scene,
    fish: toInt(obj.f, 0),
    food: toInt(obj.fd, 0),
    bubbles: toInt(obj.b, 0),
    particles: toInt(obj.p, 0),
    fireworks: toInt(obj.fw, 0),
    heapKb: toInt(obj.hp, 0),
    tick: toInt(obj.tk, 0),
    addSeq: toInt(obj.as, 0),
    lastFishId: toInt(obj.lf, 0),
    lastFishRarity: toInt(obj.lr, 0),
    lastFishStage: toInt(obj.ls, 2),
    lastFishReplaced: Number(obj.rp) === 1,
    kelpGrowth: obj.kg === undefined ? true : Number(obj.kg) === 1,
    kelpHeight: toInt(obj.kh, 0),
    fishMax: toInt(obj.fm, DEFAULT_FISH_MAX),
    fishPending: Number(obj.pd) === 1,
    releaseSuggest: toInt(obj.rc, 0),
    // 状态里带 fm 字段 = 固件支持鱼群列表与满缸确认；没有就是旧固件（小程序需降级显示）
    fishListSupported: obj.fm !== undefined
  };
}

/**
 * 把鱼群列表的一条 [入缸序号, 物种编号, 阶段] 变成 { id, species, stage }；格式不对返回 null
 */
function parseFishEntry(entry) {
  if (!Array.isArray(entry) || entry.length < 3) {
    return null;
  }
  const id = Number(entry[0]);
  const species = Number(entry[1]);
  const stage = Number(entry[2]);
  if (!(id > 0) || KNOWN_SPECIES.indexOf(species) === -1 || !(stage >= 1 && stage <= 3)) {
    return null;
  }
  return { id, species, stage };
}

/**
 * 解析 STATE 特征推送的一段 JSON。固件用同一个特征推两种消息，按键名区分：
 *   状态     {"s":0,"f":5,...}
 *   鱼群列表 {"fsh":[[入缸序号,物种,阶段],...]}   按入缸先后，最多 8 条
 * @return {{kind:"state", state:Object}|{kind:"fish_list", fish:Array}|null}
 */
function parseBleMessage(buf) {
  const raw = bufferToString(buf).trim();
  if (!raw) return null;
  let obj;
  try {
    obj = JSON.parse(raw);
  } catch (e) {
    return null;
  }
  if (Array.isArray(obj.fsh)) {
    return { kind: "fish_list", fish: obj.fsh.map(parseFishEntry).filter(Boolean) };
  }
  if (obj.bb && typeof obj.bb === "object") {
    const mode = Math.max(0, Math.min(4, toInt(obj.bb.m, 0)));
    const rawList = Array.isArray(obj.bb.l) ? obj.bb.l : [];
    const list = rawList
      .map((k) => Number(k))
      .filter((k) => Number.isInteger(k) && k >= 0 && k < BUBU_MASCOTS.length)
      .slice(0, BUBU_MAX_COUNT);
    return { kind: "bubu", bubu: { mode, list } };
  }
  const state = parseState(obj);
  return state ? { kind: "state", state } : null;
}

/**
 * 兼容旧调用：只取状态消息；鱼群列表消息或解析失败时返回 null
 */
function parseStateBuffer(buf) {
  const msg = parseBleMessage(buf);
  return msg && msg.kind === "state" ? msg.state : null;
}

function buildSceneCmd(scene) {
  const sc = scene === "xmas" ? "xmas" : (scene === "bubu" ? "bubu" : "ocean");
  return stringToBuffer(JSON.stringify({ cmd: "scene", scene: sc }));
}

function buildBubuAddCmd(kind) {
  const k = Math.max(0, Math.min(4, Math.floor(Number(kind) || 0)));
  return stringToBuffer(JSON.stringify({ cmd: "bubu_add", kind: k }));
}

function buildBubuDelCmd(idx) {
  const i = Math.max(0, Math.min(BUBU_MAX_COUNT - 1, Math.floor(Number(idx) || 0)));
  return stringToBuffer(JSON.stringify({ cmd: "bubu_del", idx: i }));
}

function buildBubuModeCmd(mode) {
  const m = Math.max(0, Math.min(4, Math.floor(Number(mode) || 0)));
  return stringToBuffer(JSON.stringify({ cmd: "bubu_mode", mode: m }));
}

function buildBubuActCmd(act) {
  const a = Math.max(1, Math.min(3, Math.floor(Number(act) || 3)));
  return stringToBuffer(JSON.stringify({ cmd: "bubu_act", act: a }));
}

function buildBubuResetCmd() {
  return stringToBuffer(JSON.stringify({ cmd: "bubu_reset" }));
}

function buildBubuQueryCmd() {
  return stringToBuffer(JSON.stringify({ cmd: "bubu" }));
}

function buildFeedCmd(count) {
  const n = Math.max(1, Math.min(10, Number(count) || 3));
  return stringToBuffer(JSON.stringify({ cmd: "feed", n }));
}

function buildFireworkCmd(count) {
  const n = Math.max(1, Math.min(5, Number(count) || 1));
  return stringToBuffer(JSON.stringify({ cmd: "firework", n }));
}

function buildAddFishCmd() {
  return stringToBuffer(JSON.stringify({ cmd: "add_fish" }));
}

/** 入缸序号的上限：与固件 main/af_ble_cmd.c 的校验一致（超过这个数的指令固件会直接忽略） */
const MAX_FISH_ID = 0x7fffffff;

/**
 * 鱼缸已满时，用户确认"放生 oldId 这条鱼，放入刚抽到的新鱼"
 *
 * @param {number} oldId 要放生的鱼的入缸序号（来自鱼群列表，必须 > 0）
 * @return {ArrayBuffer|null} 序号不合法（0 / 负数 / 非数字 / 超出固件上限）时返回 null，调用方不该发
 */
function buildFishSwapCmd(oldId) {
  const id = Math.floor(Number(oldId));
  if (!(id > 0) || id > MAX_FISH_ID) {
    return null; // 固件会当成无效指令忽略，干脆不发
  }
  return stringToBuffer(JSON.stringify({ cmd: "fish_swap", old: id }));
}

/**
 * 放弃刚抽到、还没入缸的新鱼（鱼缸保持原样，本次抽鱼机会作废）
 */
function buildFishDropCmd() {
  return stringToBuffer(JSON.stringify({ cmd: "fish_drop" }));
}

/**
 * 请求设备重发一次鱼群列表（正常情况下名单一变设备就会自动推送）
 */
function buildFishListCmd() {
  return stringToBuffer(JSON.stringify({ cmd: "fish" }));
}

/**
 * 水草自动生长开关（固件会存 NVS，重启保持）
 */
function buildKelpGrowthCmd(enabled) {
  return stringToBuffer(JSON.stringify({ cmd: "kelp", growth: enabled ? 1 : 0 }));
}

/**
 * 全部水草剪到指定高度（格，4..106；缺省 43 ≈ 出厂平均高度）
 */
function buildKelpTrimCmd(heightCells) {
  const h = Math.max(4, Math.min(106, Math.round(Number(heightCells) || 43)));
  return stringToBuffer(JSON.stringify({ cmd: "ktrim", h }));
}

function buildStatusCmd() {
  return stringToBuffer(JSON.stringify({ cmd: "status" }));
}

/**
 * 将蓝牙 RSSI 转为 1~4 格信号强度等级
 */
function rssiToLevel(rssi) {
  const val = Number(rssi);
  if (val >= -55) return 4;
  if (val >= -70) return 3;
  if (val >= -85) return 2;
  return 1;
}

module.exports = {
  SERVICE_UUID,
  CMD_CHAR_UUID,
  STATE_CHAR_UUID,
  RARITY_META,
  STAGE_NAMES,
  FISH_SPECIES,
  KNOWN_SPECIES,
  DEFAULT_FISH_MAX,
  BUBU_MAX_COUNT,
  BUBU_MASCOTS,
  BUBU_MODES,
  BUBU_DEFAULT_MODE,
  getBubuMeta,
  getBubuModeMeta,
  getFishMeta,
  formatCooldown,
  normalizeUuid,
  isPrismDevice,
  isAsciiFishDevice,
  parseStateBuffer,
  parseBleMessage,
  buildSceneCmd,
  buildBubuAddCmd,
  buildBubuDelCmd,
  buildBubuModeCmd,
  buildBubuActCmd,
  buildBubuResetCmd,
  buildBubuQueryCmd,
  buildFeedCmd,
  buildFireworkCmd,
  buildAddFishCmd,
  buildFishSwapCmd,
  buildFishDropCmd,
  buildFishListCmd,
  buildKelpGrowthCmd,
  buildKelpTrimCmd,
  buildStatusCmd,
  rssiToLevel
};
