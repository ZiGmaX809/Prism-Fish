/**
 * @file fish_sprites.cpp
 * @brief 手绘像素鱼点阵数据（13 种，共 39 张精灵，覆盖 N/R/SR/SSR 稀有度）。blitter 见 fish_sprite_blit.cpp。
 *
 * 点阵图语法：
 *   - 每个字符串是精灵的一行；'.' = 透明像素；
 *   - '0'..'9'/'a'..'f' = 物种 16 色调色板索引（见 fish_renderer.cpp 的 kPalXxx 表）；
 *   - 所有图都按「朝右游」绘制（头在右、尾在左），朝左由 blitter 镜像；
 *   - 摆尾由 blitter 按 wave_phase 对 c < tail_x 的尾部列做柔和正弦剪切；
 *   - 眼睛统一为 2x2：7(眼白)+6(瞳孔)，眨眼时在 eye_y 行盖 2px 深色眼睑线；
 *   - 灯笼鱼诱饵统一用索引 'e'/'f'，blit_lantern_lure_glow 会为其绘制暖金微光。
 */

#include "fish_sprites.hpp"

namespace ascii_ocean::detail {
namespace {

/* ========================================================================== */
/* 点阵图数据（全部朝右；'.'=透明，十六进制字符=调色板索引）                    */
/* ========================================================================== */

/* ---- kSprGlow (38x12, eye=(33,5), tail_x=9) ---- */
const char* const kArtGlow[12] = {
    "......................................",
    "595.............5555555...............",
    ".5995..........555552225..............",
    "..5995.......222222222222222222.......",
    "..555995..2222222222888222222222222...",
    "...5559952382888888833388888883227622.",
    "....5555934e8ddeeedddeeedddeeed3366cc1",
    "...999999cccd4444444444444554bb44cc...",
    "..555599....ccccc444ccc44449bbccc.....",
    ".55599.........55ccccccccccc..........",
    "5599...........55555555...............",
    ".................5555.................",
};

/* ---- kSprGoldFry (12x6, eye=(7,2), tail_x=3) ---- */
const char* const kArtFryGold[6] = {
    "5.....55....",
    "55..22222...",
    ".5523337632.",
    ".5523446642.",
    "55..444cc...",
    "5...........",
};

/* ---- kSprGoldAdult (24x11, eye=(19,4), tail_x=6) ---- */
const char* const kArtGoldAdult[11] = {
    "...........555..........",
    "595.......5555555.......",
    ".5995....2222222222.....",
    "..5995.22222222222222...",
    "..555922288888888337622.",
    "...555333333333333366331",
    "..9999c4433333533b3443cc",
    "..5559.cc44444494b4ccc..",
    ".5599....cccccccccc.....",
    "559.......55.555........",
    ".........5..55..........",
};

/* ---- kSprGoldElder (30x14, eye=(24,6), tail_x=8) ---- */
const char* const kArtGoldElder[14] = {
    "5.............5555............",
    "59...........59955599.........",
    "5995........5555555555........",
    ".5995......2222222222222......",
    "..55995..22222222222222222....",
    "...5599522222222222222222222..",
    "...55599333888888888888376222.",
    "...999993333333333333333663331",
    "...55599c443333333533b333444c.",
    "..55599..cc4444444494b444ccc..",
    ".5559......ccc444444ccccc.....",
    "5599..........cccccc..........",
    "59..........55..555...........",
    "5..........5...55.............",
};

/* ---- kSprClownFry (12x6, eye=(7,2), tail_x=3) ---- */
const char* const kArtFryClown[6] = {
    "55...55.....",
    "55..2a222...",
    ".5522a37632.",
    ".5522a36632.",
    "55..babb4...",
    "55..........",
};

/* ---- kSprClownAdult (24x11, eye=(20,4), tail_x=6) ---- */
const char* const kArtClownAdult[11] = {
    "............55..........",
    "...5......5955955.......",
    "..595....5baab22bab.....",
    ".55995..22baab22bab22...",
    "555599bab2baaab2bab276..",
    "555559bab2baaab2bab2662b",
    "599999bab8baaabbbab33333",
    ".55599.ab3baaab3bab333..",
    "..599....3baab33bab3....",
    "...9......555...........",
    "...........5............",
};

/* ---- kSprClownElder (30x14, eye=(25,6), tail_x=8) ---- */
const char* const kArtClownElder[14] = {
    "..............555.............",
    "............55955595..........",
    "..555.......555555555.........",
    ".55955.....52baab222baab......",
    "5555955...222baab222baab22....",
    "55995955.ab22baaab22baab222...",
    "55559995bab22baaab22baab27622.",
    "59999999bab28baaab22baab26622b",
    "55559995bab83baaabb8baab333333",
    "5599595..ab33baaabb3baab3333..",
    ".55595.....33baaab33baab33....",
    "..595.........aab333ba........",
    "............555...............",
    ".............5................",
};

/* ---- kSprBassFry (12x6, eye=(7,2), tail_x=3) ---- */
const char* const kArtFryBass[6] = {
    "5...5.5.....",
    "55..55222...",
    ".55233a7632.",
    ".5523446642.",
    "55..444cc...",
    "5...........",
};

/* ---- kSprBassAdult (24x11, eye=(20,4), tail_x=6) ---- */
const char* const kArtBassAdult[11] = {
    ".........5.5.5.5........",
    "........55555555555.....",
    "5955.....5959595959.....",
    ".59955...222222222222...",
    "...59922222222222222762.",
    "....55333883883583836632",
    "...999cc3443aa3a9444111c",
    ".55599..ccc444444cccc...",
    "5599.......cccccc.......",
    "..........555.55........",
    "..........5.............",
};

/* ---- kSprBassElder (30x14, eye=(25,5), tail_x=8) ---- */
const char* const kArtBassElder[14] = {
    "..........5..5..5..5..5.......",
    "..........55555555555555......",
    "555.......59595959595959......",
    ".995.......555522222225.......",
    "..5995.....222222222222222....",
    "...55995.2222222222222222762..",
    "....55992228838838838838366322",
    "....99993aa333333335333333333c",
    "...55599c444aa3aa3aa9aa441111.",
    "..5559...ccc44444444444cccc...",
    ".559........ccccccccccc.......",
    "599.........555..55...........",
    "............55................",
    "..............................",
};

/* ---- kSprFlyFry (12x6, eye=(7,2), tail_x=3) ---- */
const char* const kArtFryFly[6] = {
    "5...........",
    "55..22222...",
    ".5523337642.",
    ".55244466c2.",
    "55...554c...",
    "5...........",
};

/* ---- kSprFlyAdult (24x11, eye=(20,4), tail_x=6) ---- */
const char* const kArtFlyAdult[11] = {
    "........................",
    "595.....................",
    ".5995..........5555.....",
    "..5995....2222222222....",
    "...5995222222222222276..",
    "...555233888888888836621",
    "...999ccc34444aaaaa4ccc.",
    "..55599..aaaaacccccc....",
    ".5599..........5555.....",
    "559.....................",
    "........................",
};

/* ---- kSprFlyWings (24x13, eye=(20,5), tail_x=6) ---- */
const char* const kArtFlyWings[13] = {
    "........55..............",
    "........5955............",
    ".........5995...........",
    "595.......5599..........",
    ".5995.....2222222222....",
    "..5995.222222222222276..",
    "...599233888888888836621",
    "...555ccc34444444444ccc.",
    "...9999..ccccccccccc....",
    "..55599...aaaa55555.....",
    ".5599....aaa55..........",
    "559......a55............",
    "........a55.............",
};

/* ---- kSprFlyElder (30x14, eye=(25,6), tail_x=8) ---- */
const char* const kArtFlyElder[14] = {
    "..............................",
    "59............................",
    ".595...............5555.......",
    ".5599.............555555......",
    "..55995........2222222........",
    "...55995..2222222222222222....",
    "....559922222228888888222762..",
    "....99993338888333333388366321",
    "...55599cc4444443aaaaaaa443cc.",
    "..55599...caaaaaaa4cccccccc...",
    ".5559...........ccc55555......",
    ".559...............5555.......",
    "55............................",
    "..............................",
};

/* ---- kSprFlyElderWings (32x15, eye=(27,6), tail_x=8) ---- */
const char* const kArtFlyElderWings[15] = {
    "..........555...................",
    "..........59955.................",
    "...........59995................",
    "595.........55999...............",
    ".5995.......5555999.5555........",
    "..59955......522222222225.......",
    "...559955.2222222222222222276...",
    "....555922322288888888882226622.",
    "....9999333388333333333383333331",
    "...55555ccc44444444444444444ccc.",
    "..555599...ccccccccccccccccc....",
    "..5599......aaaaa5..5555........",
    ".559.......aaaa55...............",
    "59.........a555.................",
    "..........a55a..................",
};

/* ---- kSprGuppyFry (12x6, eye=(7,2), tail_x=4) ---- */
const char* const kArtFryGuppy[6] = {
    "5a...5......",
    "5ab.22222...",
    "55ab2337632.",
    "55ab23466c2.",
    "5a...44cc...",
    "5...........",
};

/* ---- kSprGuppyAdult (18x9, eye=(14,3), tail_x=9) ---- */
const char* const kArtGuppyAdult[9] = {
    "....a.............",
    "..bdaa.....bd.....",
    "bbbaaa55...2222...",
    "bbbada55522222762.",
    "bbdaaa555388886632",
    "bbbaad5553344443c1",
    "bbbdaa555ccccccc..",
    ".bbaaad...........",
    "....d.............",
};

/* ---- kSprGuppyElder (22x11, eye=(18,4), tail_x=11) ---- */
const char* const kArtGuppyElder[11] = {
    ".....d................",
    "..bbaaa.......bdb.....",
    ".bbbaada5....bdbb.....",
    "bbbadaa555..22222222..",
    "bbbaaaa555522222227622",
    "bbbaada555538888836631",
    "bbbdaaa5555343333344c.",
    "bbbaaad5555cc44444cc..",
    "bbbadaaa5....ccccc....",
    "..bbaaa...............",
    ".....d................",
};

/* ---- kSprBlueTangFry (12x6, eye=(7,2), tail_x=3) ---- */
const char* const kArtFryBlueTang[6] = {
    "55...55.....",
    "55..22222...",
    ".552aa3762..",
    ".5523336632.",
    "55..5555....",
    "55..........",
};

/* ---- kSprBlueTangAdult (24x12, eye=(19,4), tail_x=6) ---- */
const char* const kArtBlueTangAdult[12] = {
    ".............55.........",
    "..........552222555.....",
    ".........2222222222.....",
    "...55...22aaaaaaa2222...",
    "555955522a4444444a2762..",
    "55559952aa4444444a366222",
    "5999999333aaaaaaa3333331",
    "55559953333333333333333.",
    "...95...33333333333333..",
    "........333333333333....",
    ".........55333335555....",
    "...........555555.......",
};

/* ---- kSprBlueTangElder (28x14, eye=(23,5), tail_x=7) ---- */
const char* const kArtBlueTangElder[14] = {
    "...............555..........",
    "............5552555555......",
    "..........22222222222555....",
    ".........22222222222222.....",
    "..5555..2222aaaaaaaa2222....",
    "55599552222a44444444a22762..",
    "555599922aaa44444444a226622.",
    "599999933333aaaaaaaa33332332",
    "5555999333333333333333333331",
    "..5995..333333333333333333..",
    "..........333333333333333...",
    "...........333333333333.....",
    "...........55555555555......",
    "...............555..........",
};

/* ---- kSprAngelFry (12x10, eye=(6,4), tail_x=2) ---- */
const char* const kArtAngelFry[10] = {
    "....5.......",
    "...59.......",
    "...55.......",
    "..5a522.....",
    ".55a53762...",
    "555a536632..",
    ".55a54442...",
    "...55.......",
    "...59.......",
    "....5.......",
};

/* ---- kSprAngelAdult (20x18, eye=(14,7), tail_x=5) ---- */
const char* const kArtAngelAdult[18] = {
    "......9.............",
    "......a9............",
    "......a59...........",
    "......a55a..........",
    "......a55aa.........",
    "......a52aa222......",
    "......a22aa222aa....",
    ".5a55.a22aa2227622..",
    "555a55a33aa33366222.",
    "5555a5a33aa333aa3331",
    "5aaaaaa33aa333aa444.",
    ".55a5.a44aa444aa44..",
    "......a44aa444aa....",
    "......a54aa954......",
    "......a55a.95.......",
    "......a55..95.......",
    "......a5...95.......",
    "......9....95.......",
};

/* ---- kSprAngelElder (24x22, eye=(17,10), tail_x=6) ---- */
const char* const kArtAngelElder[22] = {
    ".......9................",
    ".......a95..............",
    ".......a59a.............",
    ".......a55aa............",
    ".......a55aaa...........",
    ".......a55aaa9..........",
    ".......a55aaa2222.......",
    "...5...a52aaa2222aa.....",
    "..5a5..a22aaa2222aa2....",
    "555aa5.a22aaa2222aa222..",
    "5555a55a33aaa3333763222.",
    "55555a5a33aaa33336633331",
    "5aaaaaaa33aaa3333aa3444.",
    "5555a5.a44aaa3333aa444..",
    "..5aa..a44aaa4444aa4....",
    "...a...a54aaa4444aa.....",
    ".......a55aaa4444.......",
    ".......a55aaa95.........",
    ".......a55aa.95.........",
    ".......a55a..95.........",
    ".......a59...95.........",
    ".......9.....95.........",
};

/* ---- kSprPufferFry (12x8, eye=(6,2), tail_x=2) ---- */
const char* const kArtPufferFry[8] = {
    "............",
    "...2222.....",
    "..23347632..",
    "55233466432.",
    "5523444444b.",
    "..34444cb...",
    "...cccc.....",
    "............",
};

/* ---- kSprPufferAdult (20x12, eye=(15,4), tail_x=4) ---- */
const char* const kArtPufferAdult[12] = {
    "....................",
    ".......5522222......",
    "......2222b22b222...",
    ".....22b2222222b22..",
    "..5.222222222227622.",
    "559522b22b22b3266222",
    "5592333333333333333b",
    "5999c3333333553333cc",
    ".595cccccc3339ccccc.",
    ".....ccccccccccccc..",
    ".......cccccccccc...",
    ".......55.ccc.......",
};

/* ---- kSprPufferPuffed (22x18, eye=(15,6), tail_x=4) ---- */
const char* const kArtPufferPuffed[18] = {
    "...........a..........",
    "........a..a..a.......",
    ".....a..2222222.a.....",
    "......a222222222.a....",
    "......22222b22222.....",
    ".....222b22222b222....",
    "....22222222222762....",
    ".55.222222b22b26622...",
    ".595222b33222333b22...",
    ".559333333333333333b..",
    ".599c3333b33b33333b...",
    ".5..cc333333553c3ccb..",
    ".....ccccc3339cccc....",
    ".....ccccccccccccc....",
    "......ccccccccccc.....",
    "......acccccccca.a....",
    ".....a..a.ccc.a.a.....",
    "...........a..........",
};

/* ---- kSprPufferElder (24x14, eye=(18,5), tail_x=5) ---- */
const char* const kArtPufferElder[14] = {
    "........................",
    "........55.22222........",
    "........222b22b2222.....",
    "......22b22222222b222...",
    ".....22222222222222222..",
    ".595.22222222222227622..",
    "5599223b22b32b23b266222.",
    "5559c33333333333333333b.",
    "59999c3333333355333333c.",
    "55595ccc33333339333ccc..",
    "..95..cccccccccccccccc..",
    ".......cccccccccccccc...",
    "........ccccccccccc.....",
    "............ccc.........",
};

/* ---- kSprPufferElderPuff (26x20, eye=(18,7), tail_x=5) ---- */
const char* const kArtPufferElderPuffed[20] = {
    ".............a............",
    "..........a..a..a.........",
    "......a...2222222..a......",
    ".......a22222222222.a.....",
    ".......22222b2222222......",
    "......222b222222b2222.....",
    "......222222222222222.....",
    ".5...22222222222227622....",
    ".5955222222b22b2226622....",
    ".559522b3233222332b322....",
    ".555933333333333333333b...",
    ".55953333333333333333b....",
    ".59..ccc3b333355333cccb...",
    ".....cccc3cc3339c3ccc.....",
    "......ccccccccccccccc.....",
    ".......ccccccccccccc......",
    "........ccccccccccc.a.....",
    ".......a.ccccccccc.a......",
    "......a...a.ccc.a.........",
    ".............a............",
};

/* ---- kSprLanternFry (16x10, eye=(10,4), tail_x=4) ---- */
const char* const kArtLanternFry[10] = {
    "............ee..",
    "............ef..",
    "...........2.e..",
    "5.....222322....",
    "55...22333762...",
    ".5552233336642..",
    ".55522333344db..",
    "55....23344db...",
    "5......222......",
    "................",
};

/* ---- kSprLanternAdult (26x14, eye=(19,5), tail_x=6) ---- */
const char* const kArtLanternAdult[14] = {
    "......................eee.",
    "...................2222f..",
    "..................2...eee.",
    "............555552........",
    "5955.......5222222222.....",
    ".59955...22222222227622...",
    "..5599522222222222266222..",
    "...55592222233333333333...",
    "..999993333333333333.d1b..",
    ".55599..383338383..b1bd...",
    "5599......38...11bdddd....",
    "...........d11ddd.........",
    "..........................",
    "..........................",
};

/* ---- kSprLanternElder (30x16, eye=(22,6), tail_x=7) ---- */
const char* const kArtLanternElder[16] = {
    "..........................eee.",
    "......................2222.f..",
    ".....................22...eee.",
    "...............5555.22........",
    "595...........555222222.......",
    ".5995........2222222222222....",
    "..59995....2222222222276222...",
    "...55995.2222222222222662322..",
    "....55592222222223333333333...",
    "...9999933233333333333333.1b..",
    "..555999.3333333333333.11bdd..",
    ".5559.....838383838..1bdddd...",
    "559........d5555.111bdddd.....",
    "............5d11dddd..........",
    "................5.............",
    "..............................",
};

/* ---- kSprKoiFry (12x6, eye=(7,2), tail_x=3) ---- */
const char* const kArtFryKoi[6] = {
    "5....55.....",
    "55..2a2b2...",
    ".55223376a2.",
    ".5523346642.",
    "55..444cc...",
    "5...........",
};

/* ---- kSprKoiAdult (26x11, eye=(21,4), tail_x=6) ---- */
const char* const kArtKoiAdult[11] = {
    "..........................",
    "55.............5555.......",
    "5995.........2bbbbb.......",
    ".55995..aaaa22bbbb2222aa..",
    "..559952aaaa222bbb22276aa.",
    "...5552bbaaa88888888366222",
    "...99943aaa33333333444334b",
    "..55599444444444444444445.",
    ".5599......44444444......5",
    "559........555.55.........",
    "...........5..............",
};

/* ---- kSprKoiElder (32x13, eye=(26,6), tail_x=8) ---- */
const char* const kArtKoiElder[13] = {
    "................................",
    "55................55555.........",
    "5995.............55555555.......",
    ".5595...........5.bbbb..........",
    "..55995.....22222bbbbbb22.......",
    "...55995.aaaaaa22bbbbb22222aaa..",
    "....55992aaaaaa222bbb2222276aaa.",
    "....99992bbaaaa88888888883662232",
    "...555993aaaaa33333333333344334b",
    "..55599.4444a44443344444444445..",
    ".5559......444444444444444....5.",
    "5559.........555.445............",
    "59...........5..................",
};

/* ---- kSprDragon (40x14, eye=(34,4), tail_x=9) ---- */
const char* const kArtDragon[14] = {
    "........................................",
    "..555..........5555555..................",
    ".59555........59555955595...............",
    ".559955......59222222222222222222222222.",
    "55559995...22222222222222222222222763311",
    "555555995.22222222222222228888883b6611..",
    "555555559228888888888888883ab444b444.d..",
    "599999999a843ab33ab33ab33ab44abb...d..d.",
    "55555555944ab44ab44ab44ab44ab.......d..d",
    "55555599....4ab44ab44ab44a..............",
    ".555999......5555.....5555..............",
    ".55995........95559555955...............",
    "..955..........9555955..................",
    "........................................",
};

/* ---- kSprTurtleFry (12x6, eye=(8,3), tail_x=2) ---- */
const char* const kArtTurtleFry[6] = {
    "............",
    "...3443.....",
    "..34843.99..",
    "..234329769.",
    "...d.d.9669.",
    "........99..",
};

/* ---- kSprTurtleAdult (22x12, eye=(19,5), tail_x=3) ---- */
const char* const kArtTurtleAdult[12] = {
    "......................",
    ".......444454.........",
    ".....4544445444.......",
    "....885888858888......",
    "...4445333353444.9999.",
    "..44335333353333999769",
    "..3332222222222349966.",
    "..aaaaaaaaaaaaaaa.9...",
    ".9..dd.......dd.......",
    "...dd.......ddd.......",
    "...........dd.........",
    "......................",
};

/* ---- kSprTurtleElder (30x14, eye=(26,6), tail_x=4) ---- */
const char* const kArtTurtleElder[14] = {
    "..............................",
    ".......454444454444...........",
    "......44544444544445..........",
    "....888858888858888584........",
    "...4444353333353333544...99...",
    "...4443353333353333544.999999.",
    "...333335333335333353349997699",
    "...32222222222222222223999665.",
    "..9aaaaaaaaaaaaaaaaaaaa99999..",
    ".99..ddd..........ddd.........",
    "....ddd..........ddd..........",
    "...ddd..........dddd..........",
    "................dd............",
    "..............................",
};

/* ---- 精灵检索表：按 [物种][阶段] 存放（展翼/鼓肚变体单独分支） ---- */
struct StageRow {
  const FishSprite* fry;
  const FishSprite* adult;
  const FishSprite* elder;
};

const FishSprite kSprGlow             = {38, 12, 33,  5,  9, kArtGlow};
const FishSprite kSprGoldFry          = {12,  6,  7,  2,  3, kArtFryGold};
const FishSprite kSprGoldAdult        = {24, 11, 19,  4,  6, kArtGoldAdult};
const FishSprite kSprGoldElder        = {30, 14, 24,  6,  8, kArtGoldElder};
const FishSprite kSprClownFry         = {12,  6,  7,  2,  3, kArtFryClown};
const FishSprite kSprClownAdult       = {24, 11, 20,  4,  6, kArtClownAdult};
const FishSprite kSprClownElder       = {30, 14, 25,  6,  8, kArtClownElder};
const FishSprite kSprBassFry          = {12,  6,  7,  2,  3, kArtFryBass};
const FishSprite kSprBassAdult        = {24, 11, 20,  4,  6, kArtBassAdult};
const FishSprite kSprBassElder        = {30, 14, 25,  5,  8, kArtBassElder};
const FishSprite kSprFlyFry           = {12,  6,  7,  2,  3, kArtFryFly};
const FishSprite kSprFlyAdult         = {24, 11, 20,  4,  6, kArtFlyAdult};
const FishSprite kSprFlyWings         = {24, 13, 20,  5,  6, kArtFlyWings};
const FishSprite kSprFlyElder         = {30, 14, 25,  6,  8, kArtFlyElder};
const FishSprite kSprFlyElderWings    = {32, 15, 27,  6,  8, kArtFlyElderWings};
const FishSprite kSprGuppyFry         = {12,  6,  7,  2,  4, kArtFryGuppy};
const FishSprite kSprGuppyAdult       = {18,  9, 14,  3,  9, kArtGuppyAdult};
const FishSprite kSprGuppyElder       = {22, 11, 18,  4, 11, kArtGuppyElder};
const FishSprite kSprBlueTangFry      = {12,  6,  7,  2,  3, kArtFryBlueTang};
const FishSprite kSprBlueTangAdult    = {24, 12, 19,  4,  6, kArtBlueTangAdult};
const FishSprite kSprBlueTangElder    = {28, 14, 23,  5,  7, kArtBlueTangElder};
const FishSprite kSprAngelFry         = {12, 10,  6,  4,  2, kArtAngelFry};
const FishSprite kSprAngelAdult       = {20, 18, 14,  7,  5, kArtAngelAdult};
const FishSprite kSprAngelElder       = {24, 22, 17, 10,  6, kArtAngelElder};
const FishSprite kSprPufferFry        = {12,  8,  6,  2,  2, kArtPufferFry};
const FishSprite kSprPufferAdult      = {20, 12, 15,  4,  4, kArtPufferAdult};
const FishSprite kSprPufferPuffed     = {22, 18, 15,  6,  4, kArtPufferPuffed};
const FishSprite kSprPufferElder      = {24, 14, 18,  5,  5, kArtPufferElder};
const FishSprite kSprPufferElderPuff  = {26, 20, 18,  7,  5, kArtPufferElderPuffed};
const FishSprite kSprLanternFry       = {16, 10, 10,  4,  4, kArtLanternFry};
const FishSprite kSprLanternAdult     = {26, 14, 19,  5,  6, kArtLanternAdult};
const FishSprite kSprLanternElder     = {30, 16, 22,  6,  7, kArtLanternElder};
const FishSprite kSprKoiFry           = {12,  6,  7,  2,  3, kArtFryKoi};
const FishSprite kSprKoiAdult         = {26, 11, 21,  4,  6, kArtKoiAdult};
const FishSprite kSprKoiElder         = {32, 13, 26,  6,  8, kArtKoiElder};
const FishSprite kSprDragon           = {40, 14, 34,  4,  9, kArtDragon};
const FishSprite kSprTurtleFry        = {12,  6,  8,  3,  2, kArtTurtleFry};
const FishSprite kSprTurtleAdult      = {22, 12, 19,  5,  3, kArtTurtleAdult};
const FishSprite kSprTurtleElder      = {30, 14, 26,  6,  4, kArtTurtleElder};

constexpr StageRow kStageTable[static_cast<size_t>(SpeciesId::kCount)] = {
    /* 0  kGlowFish    */ {&kSprGlow,         &kSprGlow,          &kSprGlow},
    /* 1  kGoldfish    */ {&kSprGoldFry,      &kSprGoldAdult,     &kSprGoldElder},
    /* 2  kClownfish   */ {&kSprClownFry,     &kSprClownAdult,    &kSprClownElder},
    /* 3  kBass        */ {&kSprBassFry,      &kSprBassAdult,     &kSprBassElder},
    /* 4  kFlyingFish  */ {&kSprFlyFry,       &kSprFlyAdult,      &kSprFlyElder},
    /* 5  kGuppy       */ {&kSprGuppyFry,     &kSprGuppyAdult,    &kSprGuppyElder},
    /* 6  kBlueTang    */ {&kSprBlueTangFry,  &kSprBlueTangAdult, &kSprBlueTangElder},
    /* 7  kAngelfish   */ {&kSprAngelFry,     &kSprAngelAdult,    &kSprAngelElder},
    /* 8  kPuffer      */ {&kSprPufferFry,    &kSprPufferAdult,   &kSprPufferElder},
    /* 9  kLanternFish */ {&kSprLanternFry,   &kSprLanternAdult,  &kSprLanternElder},
    /* 10 kKoi         */ {&kSprKoiFry,       &kSprKoiAdult,      &kSprKoiElder},
    /* 11 kDragonFish  */ {&kSprDragon,       &kSprDragon,        &kSprDragon},
    /* 12 kSeaTurtle   */ {&kSprTurtleFry,    &kSprTurtleAdult,   &kSprTurtleElder},
};

} // namespace

/* ========================================================================== */
/* 精灵检索                                                                   */
/* ========================================================================== */

const FishSprite* get_species_sprite(SpeciesId sp, LifeStage st, bool wings_spread) {
  // 飞鱼展翼姿态
  if ((sp == SpeciesId::kFlyingFish) && wings_spread) {
    if (st == LifeStage::kElder) return &kSprFlyElderWings;
    if (st == LifeStage::kAdult) return &kSprFlyWings;
  }
  // 河豚鼓肚姿态
  if ((sp == SpeciesId::kPuffer) && wings_spread) {
    if (st == LifeStage::kElder) return &kSprPufferElderPuff;
    if (st == LifeStage::kAdult) return &kSprPufferPuffed;
  }
  const size_t idx = static_cast<size_t>(sp);
  if (idx >= static_cast<size_t>(SpeciesId::kCount)) return &kSprGoldFry;
  const StageRow& row = kStageTable[idx];
  switch (st) {
    case LifeStage::kFry:   return row.fry;
    case LifeStage::kElder: return row.elder;
    default:                return row.adult;
  }
}

} // namespace ascii_ocean::detail
