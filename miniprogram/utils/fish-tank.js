/**
 * 鱼缸页面的纯数据逻辑：把固件下发的鱼群列表变成页面展示结构，
 * 以及"鱼缸已满、等用户确认放生谁"时的面板数据。
 *
 * 本文件不依赖 wx.*，只依赖 ble.js 里的静态元数据，所以可以在 Node 里直接单测
 * （页面逻辑 pages/index/index.js 必须跑在微信开发者工具里，没法自动测，
 *   所以能抽出来的判断都放在这里）。
 *
 * 固件侧的约定（与 main/af_ble.c、main/main.cpp 对应）：
 *   - 鱼缸上限 8 条（出厂 5 条）
 *   - 抽到新鱼时鱼缸已满：固件不擅自替换，把新鱼挂起并推送 fishPending=true，
 *     等小程序发 {"cmd":"fish_swap","old":<入缸序号>} 或 {"cmd":"fish_drop"}
 *   - 入缸序号在设备重启后会重新分配，所以每次连接都以新下发的列表为准
 */
const ble = require("./ble");

/**
 * 鱼的图片路径：miniprogram/images/fish/ 下由固件同款像素精灵生成的 PNG
 * （fish-<物种编号>-<阶段>.png，阶段 1幼 2成 3长老）。
 * 物种/阶段不在合法范围时返回空串，页面就不显示图（坏数据不至于裂图）。
 */
function fishImagePath(species, stage) {
  const sp = Number(species);
  const stg = Number(stage);
  if (ble.KNOWN_SPECIES.indexOf(sp) === -1 || !(stg >= 1 && stg <= 3)) {
    return "";
  }
  return "/images/fish/fish-" + sp + "-" + stg + ".png";
}

/** 一条鱼的展示信息：图片 + 名称 + 稀有度徽章 + 阶段。id 为 0 表示"还没入缸的新鱼" */
function describeFish(species, stage, id) {
  const meta = ble.getFishMeta(species);
  const rMeta = ble.RARITY_META[meta.rarity] || ble.RARITY_META[0];
  return {
    id,
    img: fishImagePath(species, stage),
    name: meta.name,
    rarityCode: rMeta.code,
    rarityCls: rMeta.cls,
    stageName: ble.STAGE_NAMES[stage] || "成鱼"
  };
}

/**
 * 把固件鱼群列表 [[入缸序号,物种,阶段],...] 解析后的数组变成页面展示用的列表。
 * 入缸序号不合法（<= 0）的条目直接丢掉。
 */
function buildFishList(entries) {
  return (Array.isArray(entries) ? entries : []).map((entry) => describeFish(entry.species, entry.stage, entry.id)).filter((fish) => fish.id > 0);
}

/**
 * 满缸确认面板的候选项：每条鱼 + 是否为设备建议放生的那条
 * （设备建议 = 最普通且入缸最早的一条，见引擎 suggested_release_id）
 */
function buildSwapOptions(fishList, suggestId) {
  const suggested = Number(suggestId) > 0 ? Number(suggestId) : 0;
  return fishList.map((fish) => ({ ...fish, recommended: fish.id === suggested }));
}

/** 默认选中的旧鱼：优先设备建议的那条，没有建议就选入缸最早的一条；空列表返回 0 */
function pickDefaultVictimId(options) {
  const recommended = options.find((fish) => fish.recommended);
  if (recommended) {
    return recommended.id;
  }
  return options.length > 0 ? options[0].id : 0;
}

/** 重新选择：原来选中的那条还在列表里就保留用户的选择，否则退回默认 */
function pickVictimId(options, preferredId) {
  if (options.some((fish) => fish.id === preferredId)) {
    return preferredId;
  }
  return pickDefaultVictimId(options);
}

/**
 * 组装"鱼缸已满，请选择放生谁"的面板数据。
 *
 * @param {Object} state         最新状态（取 releaseSuggest / lastFishId / lastFishStage）
 * @param {Array}  fishList      当前鱼群列表（可能还是空的：面板先弹出，列表到达后再刷新）
 * @param {number} preferredId   尽量保持选中的入缸序号；传 0 表示用默认
 */
function buildSwapSheet(state, fishList, preferredId) {
  const safeState = state || {};
  const options = buildSwapOptions(fishList, safeState.releaseSuggest);
  return {
    newFish: describeFish(safeState.lastFishId, safeState.lastFishStage, 0),
    options,
    selectedId: pickVictimId(options, Number(preferredId))
  };
}

/**
 * 是否需要为"等用户确认的新鱼"弹出替换面板。
 *
 * 固件每次状态推送（命令后最短 200ms、平时每 2 秒）都带 fishPending=true，直到用户处理完；
 * 用 addSeq（抽鱼序号，每抽一次 +1）记住"已经提示过的那一次"，面板就不会被周期推送反复弹出。
 * 重新连接时把 promptedSeq 重置为 -1，设备上若还有没处理完的新鱼会再次提示。
 */
function needsSwapPrompt(state, promptedSeq) {
  return Boolean(state) && state.fishPending === true && Number(state.addSeq) !== promptedSeq;
}

/** 新鱼直接入缸（鱼缸没满）时的抽卡结果卡片 */
function buildDrawResult(state) {
  return {
    ...describeFish(state.lastFishId, state.lastFishStage, 0),
    replacedName: ""
  };
}

/** 用户确认替换后的抽卡结果卡片：记下被放生的那条鱼的名字 */
function buildSwapResult(newFish, victim) {
  return {
    ...newFish,
    replacedName: victim ? victim.name : ""
  };
}

module.exports = {
  fishImagePath,
  buildFishList,
  buildSwapOptions,
  pickDefaultVictimId,
  pickVictimId,
  buildSwapSheet,
  needsSwapPrompt,
  buildDrawResult,
  buildSwapResult
};
