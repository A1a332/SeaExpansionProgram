# -*- coding: utf-8 -*-
"""
SEP 六矿 C++ 代码生成器（Monsue）
===============================
读取权威设计总表 SEP开发总览表.xlsx 的六矿相关数据，结合用户已定的 4 处缺口决策，
生成以下 C++ 源文件（放在 SEP/Source/SEP/ 下，随模块编译）：

  SEPSixMineralsItems.h/.cpp        所有六矿新物品描述符类 + 注册/借图标/传送带索引
  SEPSixMineralsRecipes.h/.cpp       所有六矿配方类（主配方 + 替代配方）
  SEPSixMineralsMilestones.h/.cpp    6 个六矿资源节点里程碑
  SEPSixMineralsMAM.h/.cpp           4 条 MAM 研究分支（锌/钛/镁/镭）
  SEPSixMineralsSpaceElevator.h/.cpp 6 个太空电梯新增交付项

设计铁律（用户 2026-11-12 定）：
  - 原版 MAM / 太空电梯 / 机器配方 / 硬盘替代配方 一律不动；六矿（锌/钛/镁/镭/深钇/星尘）
    及其衍生件、配方、MAM 分支、太空电梯交付项 全部由 SEP 新增。
  - 不新增任何机器建筑，全用原版机器。

缺口定案（用户 2026-11-12 拍板）：
  G1 镁锭   = 氧化镁粉×2 → 冶炼厂(2s) → 镁锭×1 (T4)
  G2 外星核心 = 深钇结晶×10 + 星尘×10 + 外星强化能源矩阵×5 + 镭废料×5 → 制造商(100s) → 外星核心×1 (T10/P5)
  G3 两种新流体 = FGFluidDescriptor + 管道；接原版海水/硫酸
  G4 图标文档多出项全纳入：
       钛粉   = 钛渣（粉末）×2 → 构造器(4s) → 钛粉×2 (T3)
       星辰粉 = 星尘×1 → 构造器(4s) → 星辰粉×2 (T10)
       镭废料 = 镭燃料棒副产（每根镭燃料棒同时产 1 镭废料），进外星核心
       镁粉   = 氧化镁粉（同物，内部名 SEP_MgOxidePowder）

用法：
  python gen_sep_six_minerals.py            # 生成全部 C++
  python gen_sep_six_minerals.py --selftest # 只跑数据自证（不写文件）
  python gen_sep_six_minerals.py --emit ITEMS,RECIPES   # 只生成指定模块
"""
import os
import sys
import argparse

# ============================================================================
# 0. 原版资源/物品描述符路径表（兄弟图标/网格/传送带索引借这里）
#    路径均为一手查证的 Satisfactory 原版资产路径。
# ============================================================================
VANILLA = {
    'Copper':       '/Game/FactoryGame/Resource/RawResources/OreCopper/Desc_OreCopper.Desc_OreCopper',
    'Caterium':     '/Game/FactoryGame/Resource/RawResources/OreGold/Desc_OreGold.Desc_OreGold',
    'Stone':        '/Game/FactoryGame/Resource/RawResources/Stone/Desc_Stone.Desc_Stone',
    'Uranium':      '/Game/FactoryGame/Resource/RawResources/OreUranium/Desc_OreUranium.Desc_OreUranium',
    'Quartz':       '/Game/FactoryGame/Resource/RawResources/RawQuartz/Desc_RawQuartz.Desc_RawQuartz',
    'SAM':          '/Game/FactoryGame/Resource/RawResources/SAM/Desc_SAM.Desc_SAM',
    'Coal':         '/Game/FactoryGame/Resource/RawResources/Coal/Desc_Coal.Desc_Coal',
    'Sulfur':       '/Game/FactoryGame/Resource/RawResources/Sulfur/Desc_Sulfur.Desc_Sulfur',
    'IronIngot':    '/Game/FactoryGame/Resource/Parts/Ingots/Desc_IronIngot.Desc_IronIngot',
    'CopperIngot':  '/Game/FactoryGame/Resource/Parts/Ingots/Desc_CopperIngot.Desc_CopperIngot',
    'AluminumIngot':'/Game/FactoryGame/Resource/Parts/Ingots/Desc_AluminumIngot.Desc_AluminumIngot',
    'IronPlate':    '/Game/FactoryGame/Resource/Parts/Plates/Desc_IronPlate.Desc_IronPlate',
    'CopperWire':   '/Game/FactoryGame/Resource/Parts/Wire/Desc_CopperWire.Desc_CopperWire',
    'Screw':        '/Game/FactoryGame/Resource/Parts/Screws/Desc_Screw.Desc_Screw',
    'ModularFrame': '/Game/FactoryGame/Resource/Parts/ModularFrame/Desc_ModularFrame.Desc_ModularFrame',
    'ReinforcedIronPlate': '/Game/FactoryGame/Resource/Parts/ReinforcedIronPlate/Desc_ReinforcedIronPlate.Desc_ReinforcedIronPlate',
    'CopperPipe':   '/Game/FactoryGame/Resource/Parts/Pipes/Desc_CopperPipe.Desc_CopperPipe',
    'Concrete':     '/Game/FactoryGame/Resource/Parts/Concrete/Desc_Concrete.Desc_Concrete',
    'Battery':      '/Game/FactoryGame/Resource/Parts/Battery/Desc_Battery.Desc_Battery',
    'AIExpansionServer': '/Game/FactoryGame/Resource/Parts/AIExpansionServer/Desc_AIExpansionServer.Desc_AIExpansionServer',
    'AdaptiveControlUnit': '/Game/FactoryGame/Resource/Parts/AdaptiveControlUnit/Desc_AdaptiveControlUnit.Desc_AdaptiveControlUnit',
    'AlienEnergyMatrix': '/Game/FactoryGame/Resource/Parts/Power/Desc_AlienEnergyMatrix.Desc_AlienEnergyMatrix',
    'SingularityCell': '/Game/FactoryGame/Resource/Parts/SingularityCell/Desc_SingularityCell.Desc_SingularityCell',
    'UraniumFuelRod': '/Game/FactoryGame/Resource/Parts/NuclearFuelRod/Desc_NuclearFuelRod.Desc_NuclearFuelRod',
    'UraniumWaste': '/Game/FactoryGame/Resource/Parts/RadioactiveWaste/Desc_RadioactiveWaste.Desc_RadioactiveWaste',
    'Water':        '/Game/FactoryGame/Resource/RawResources/Water/Desc_Water.Desc_Water',
    'SulfuricAcid': '/Game/FactoryGame/Resource/RawResources/SulfuricAcid/Desc_SulfuricAcid.Desc_SulfuricAcid',
    'Biomass':      '/Game/FactoryGame/Resource/Parts/GenericBiomass/Desc_GenericBiomass.Desc_GenericBiomass',
    'Mycelia':      '/Game/FactoryGame/Resource/Parts/GenericBiomass/Desc_Mycelia.Desc_Mycelia',
}

# 机器（原版，mProducedIn 用蓝图类路径）
MACHINES = {
    'Constructor':  '/Game/FactoryGame/Buildings/Constructor/BP_Constructor.BP_Constructor_C',
    'Smelter':      '/Game/FactoryGame/Buildings/Smelter/BP_Smelter.BP_Smelter_C',
    'Assembler':    '/Game/FactoryGame/Buildings/Assembler/BP_Assembler.BP_Assembler_C',
    'Manufacturer': '/Game/FactoryGame/Buildings/Manufacturer/BP_Manufacturer.BP_Manufacturer_C',
    'Refinery':     '/Game/FactoryGame/Buildings/Refinery/BP_Refinery.BP_Refinery_C',
    'Blender':      '/Game/FactoryGame/Buildings/Blender/BP_Blender.BP_Blender_C',
    'Foundry':      '/Game/FactoryGame/Buildings/Foundry/BP_Foundry.BP_Foundry_C',
    'MinerMk4':     '/Game/FactoryGame/Buildings/Miner/BP_MinerMk4.BP_MinerMk4_C',
}

# ============================================================================
# 1. 物品清单
#    key(内部名) : (zh, en, base, sibling, form, stack, energy, desc_zh, desc_en)
#    base = 'ore' | 'item' | 'fluid'
#    sibling = VANILLA 表的键（借图标/网格/传送带索引）
#    form = 'solid' | 'fluid'
#    stack = 100 | 200 | 500
# ============================================================================
ITEMS = {
    # ---- 六矿（资源节点）----
    'SEP_ZincOre':              ('锌矿', 'Zinc Ore', 'ore', 'Copper', 'solid', 100, 0, '锌矿。海图六矿之一，T1 解锁。', 'Zinc ore. One of the six SEP sea minerals, unlocked at T1.'),
    'SEP_TitaniumOre':          ('钛矿', 'Titanium Ore', 'ore', 'Caterium', 'solid', 100, 0, '钛矿。海图六矿之一，T3 解锁。', 'Titanium ore. SEP sea mineral, unlocked at T3.'),
    'SEP_MagnesiumOre':         ('镁矿', 'Magnesium Ore', 'ore', 'Stone', 'solid', 100, 0, '镁矿。海图六矿之一，T4 解锁。', 'Magnesium ore. SEP sea mineral, unlocked at T4.'),
    'SEP_RadiumOre':            ('镭矿', 'Radium Ore', 'ore', 'Uranium', 'solid', 100, 0, '镭矿。海图六矿之一，T8 解锁。', 'Radium ore. SEP sea mineral, unlocked at T8.'),
    'SEP_DeepYttriumOre':       ('深钇矿', 'Deep Yttrium Ore', 'ore', 'Quartz', 'solid', 100, 0, '深钇矿。海图六矿之一，T10 需 Mk.4 开采。', 'Deep yttrium ore. SEP sea mineral, T10, requires Mk.4 miner.'),
    'SEP_Stardust':             ('星尘', 'Stardust', 'ore', 'SAM', 'solid', 100, 0, '星尘。Mk.4 采矿机直接产出，无独立矿。', 'Stardust. Produced directly by Mk.4 miner.'),
    # ---- 锌线 ----
    'SEP_WashedZincOre':        ('水洗锌矿', 'Washed Zinc Ore', 'item', 'Copper', 'solid', 100, 0, '水洗锌矿，冶炼厂原料。', 'Washed zinc ore, smelter feedstock.'),
    'SEP_ZincIngot':            ('锌锭', 'Zinc Ingot', 'item', 'CopperIngot', 'solid', 100, 0, '锌锭。', 'Zinc ingot.'),
    'SEP_ZincPlate':            ('锌板', 'Zinc Plate', 'item', 'IronPlate', 'solid', 200, 0, '锌板。', 'Zinc plate.'),
    'SEP_ZincDust':             ('锌粉', 'Zinc Dust', 'item', 'Coal', 'solid', 200, 0, '锌粉。', 'Zinc dust.'),
    'SEP_ZincCopperAlloyPlate':  ('锌铜合金板', 'Zinc Copper Alloy Plate', 'item', 'ReinforcedIronPlate', 'solid', 200, 0, '锌铜合金板，替代强化铁板。', 'Zinc-copper alloy plate, replaces Reinforced Iron Plate.'),
    'SEP_ZincMagnesiumAlloyPlate': ('锌镁合金板', 'Zinc Magnesium Alloy Plate', 'item', 'ReinforcedIronPlate', 'solid', 200, 0, '锌镁合金板，替代强化铁板。', 'Zinc-magnesium alloy plate, replaces Reinforced Iron Plate.'),
    'SEP_ZincWire':             ('锌导线', 'Zinc Wire', 'item', 'CopperWire', 'solid', 200, 0, '锌导线，替代铜线。', 'Zinc wire, replaces Copper Wire.'),
    'SEP_ZincScrew':            ('锌螺丝', 'Zinc Screw', 'item', 'Screw', 'solid', 200, 0, '锌螺丝。', 'Zinc screw.'),
    'SEP_ZincPlateAlloyFrame':   ('锌板镁合金框架', 'Zinc Plate Alloy Frame', 'item', 'ModularFrame', 'solid', 100, 0, '锌板镁合金框架。', 'Zinc plate alloy frame.'),
    'SEP_ZincComposite':        ('锌综合零件', 'Zinc Composite', 'item', 'AdaptiveControlUnit', 'solid', 100, 0, '锌综合零件，太空电梯 P1 交付。', 'Zinc composite, Space Elevator P1.'),
    # ---- 钛线 ----
    'SEP_WashedTitaniumOre':    ('水洗钛矿', 'Washed Titanium Ore', 'item', 'Caterium', 'solid', 100, 0, '水洗钛矿。', 'Washed titanium ore.'),
    'SEP_TitaniumSlag':         ('钛渣（粉末）', 'Titanium Slag (Powder)', 'item', 'Coal', 'solid', 200, 0, '钛渣粉末，可回收为钛粉。', 'Titanium slag powder, recyclable to titanium powder.'),
    'SEP_TitaniumIngot':        ('钛锭', 'Titanium Ingot', 'item', 'CopperIngot', 'solid', 100, 0, '钛锭。', 'Titanium ingot.'),
    'SEP_TitaniumPlate':        ('钛板', 'Titanium Plate', 'item', 'IronPlate', 'solid', 200, 0, '钛板。', 'Titanium plate.'),
    'SEP_TitaniumAlloyPlate':   ('钛合金板', 'Titanium Alloy Plate', 'item', 'ReinforcedIronPlate', 'solid', 200, 0, '钛合金板。', 'Titanium alloy plate.'),
    'SEP_TitaniumPipe':         ('钛管', 'Titanium Pipe', 'item', 'CopperPipe', 'solid', 200, 0, '钛管。', 'Titanium pipe.'),
    'SEP_TitaniumComposite':    ('钛综合零件', 'Titanium Composite', 'item', 'AdaptiveControlUnit', 'solid', 100, 0, '钛综合零件，太空电梯 P2 交付。', 'Titanium composite, Space Elevator P2.'),
    'SEP_TitaniumPowder':       ('钛粉', 'Titanium Powder', 'item', 'Coal', 'solid', 200, 0, '钛粉，由钛渣回收。', 'Titanium powder, recycled from slag.'),
    # ---- 镁线 ----
    'SEP_MgHydroxideSlurry':    ('氢氧化镁浆液', 'Magnesium Hydroxide Slurry', 'fluid', 'Water', 'fluid', 500, 0, '氢氧化镁浆液（流体）。', 'Magnesium hydroxide slurry (fluid).'),
    'SEP_WashedMgSlurry':       ('水洗氢氧化镁浆', 'Washed Mg Slurry', 'fluid', 'Water', 'fluid', 500, 0, '水洗氢氧化镁浆（流体）。', 'Washed magnesium slurry (fluid).'),
    'SEP_MgOxidePowder':       ('氧化镁粉', 'Magnesium Oxide Powder', 'item', 'Coal', 'solid', 200, 0, '氧化镁粉（即镁粉）。', 'Magnesium oxide powder.'),
    'SEP_MagnaliumPlate':      ('镁铝合金板', 'Magnalium Plate', 'item', 'ReinforcedIronPlate', 'solid', 200, 0, '镁铝合金板。', 'Magnalium plate.'),
    'SEP_TitaniumHeatShell':    ('钛合金耐热外壳', 'Titanium Heat Shell', 'item', 'Concrete', 'solid', 100, 0, '钛合金耐热外壳。', 'Titanium heat-resistant shell.'),
    'SEP_MagnesiumComposite':   ('镁综合零件', 'Magnesium Composite', 'item', 'AdaptiveControlUnit', 'solid', 100, 0, '镁综合零件，太空电梯 P3 交付。', 'Magnesium composite, Space Elevator P3.'),
    'SEP_MagnesiumIngot':       ('镁锭', 'Magnesium Ingot', 'item', 'CopperIngot', 'solid', 100, 0, '镁锭（由氧化镁粉冶炼）。', 'Magnesium ingot (smelted from MgO powder).'),
    # ---- 镭线 ----
    'SEP_RadiumIngot':          ('镭锭', 'Radium Ingot', 'item', 'CopperIngot', 'solid', 100, 0, '镭锭。', 'Radium ingot.'),
    'SEP_DeepYttriumStabilizingCore': ('深钇稳定核心', 'Deep Yttrium Stabilizing Core', 'item', 'Battery', 'solid', 100, 0, '深钇稳定核心。', 'Deep yttrium stabilizing core.'),
    'SEP_RadiumFuelRod':        ('镭燃料棒', 'Radium Fuel Rod', 'item', 'UraniumFuelRod', 'solid', 100, 0, '镭燃料棒。', 'Radium fuel rod.'),
    'SEP_RadiumWaste':          ('镭废料', 'Radium Waste', 'item', 'UraniumWaste', 'solid', 100, 0, '镭废料，产自镭燃料棒，进外星核心。', 'Radium waste, byproduct of fuel rod, feeds Alien Core.'),
    'SEP_AlienEnhancedEnergyMatrix': ('外星强化能源矩阵', 'Alien Enhanced Energy Matrix', 'item', 'AlienEnergyMatrix', 'solid', 100, 0, '外星强化能源矩阵。', 'Alien enhanced energy matrix.'),
    'SEP_RadiumComposite':      ('镭综合零件', 'Radium Composite', 'item', 'AdaptiveControlUnit', 'solid', 100, 0, '镭综合零件，太空电梯 P4 交付。', 'Radium composite, Space Elevator P4.'),
    # ---- 深钇 / 星尘 / 终局 ----
    'SEP_DeepYttriumCrystal':   ('深钇结晶', 'Deep Yttrium Crystal', 'item', 'Quartz', 'solid', 100, 0, '深钇结晶（水晶）。', 'Deep yttrium crystal.'),
    'SEP_DeepYttriumComposite': ('深钇综合零件', 'Deep Yttrium Composite', 'item', 'AIExpansionServer', 'solid', 100, 0, '深钇综合零件，太空电梯 P5 交付。', 'Deep yttrium composite, Space Elevator P5.'),
    'SEP_StardustComposite':    ('星尘综合零件', 'Stardust Composite', 'item', 'AIExpansionServer', 'solid', 100, 0, '星尘综合零件，太空电梯 P5 交付。', 'Stardust composite, Space Elevator P5.'),
    'SEP_AlienCore':            ('外星核心', 'Alien Core', 'item', 'SingularityCell', 'solid', 100, 0, '外星核心，终局交付物。', 'Alien core, end-game deliverable.'),
    'SEP_StardustPowder':      ('星辰粉', 'Stardust Powder', 'item', 'Coal', 'solid', 200, 0, '星辰粉，由星尘粉碎。', 'Stardust powder, from stardust.'),
    # ---- 菌丝体利用 ----
    'SEP_MyceliumCoating':      ('菌丝防护涂层', 'Mycelium Coating', 'item', 'Battery', 'solid', 100, 0, '菌丝防护涂层，耐辐射。', 'Mycelium coating, radiation shield.'),
}

# ============================================================================
# 2. 配方清单
#    (key, machine, duration_s, [(ing_key,count)...], [(prod_key,count)...], tier_or_phase, is_alt, note)
#    料/产物 key 既可以是 ITEMS 的键，也可以是 VANILLA 的键（原版物品，用 'vanilla:KEY' 前缀）。
# ============================================================================
VANILLA_ING = {
    'Water': 'Water', 'SulfuricAcid': 'SulfuricAcid', 'CopperIngot': 'CopperIngot',
    'AluminumIngot': 'AluminumIngot', 'CopperPipe': 'CopperPipe', 'Concrete': 'Concrete',
    'Biomass': 'Biomass', 'Mycelia': 'Mycelia', 'Stone': 'Stone',
}

def v(k):  # 原版料引用
    return 'vanilla:' + k

RECIPES = [
    # ---- 主配方（对应 配方明细表 + 缺口定案）----
    ('SEP_WashedZincOre', 'Refinery', 8, [('SEP_ZincOre', 1), (v('Water'), 16)], [('SEP_WashedZincOre', 1)], 'T1', False, '水洗锌矿'),
    ('SEP_ZincIngot', 'Smelter', 2, [('SEP_WashedZincOre', 1)], [('SEP_ZincIngot', 1)], 'T1', False, '锌锭'),
    ('SEP_ZincPlate', 'Assembler', 6, [('SEP_ZincIngot', 3)], [('SEP_ZincPlate', 2)], 'T1', False, '锌板'),
    ('SEP_ZincDust', 'Constructor', 4, [('SEP_ZincIngot', 1)], [('SEP_ZincDust', 2)], 'T1', False, '锌粉'),
    ('SEP_ZincCopperAlloyPlate', 'Assembler', 15, [('SEP_ZincIngot', 5), (v('CopperIngot'), 5)], [('SEP_ZincCopperAlloyPlate', 2)], 'T1', False, '锌铜合金板(MAM)'),
    ('SEP_ZincMagnesiumAlloyPlate', 'Assembler', 15, [('SEP_ZincIngot', 5), ('SEP_MagnesiumIngot', 5)], [('SEP_ZincMagnesiumAlloyPlate', 2)], 'T1', False, '锌镁合金板(MAM)'),
    ('SEP_ZincWire', 'Assembler', 4, [('SEP_ZincIngot', 1)], [('SEP_ZincWire', 2)], 'T1', False, '锌导线(MAM)'),
    ('SEP_WashedTitaniumOre', 'Refinery', 8, [('SEP_TitaniumOre', 1), (v('Water'), 16)], [('SEP_WashedTitaniumOre', 1)], 'T3', False, '水洗钛矿'),
    ('SEP_TitaniumSlag', 'Blender', 16, [('SEP_WashedTitaniumOre', 5), (v('SulfuricAcid'), 40)], [('SEP_TitaniumSlag', 5)], 'T3', False, '钛渣（粉末）'),
    ('SEP_TitaniumIngot', 'Smelter', 2, [('SEP_TitaniumSlag', 1)], [('SEP_TitaniumIngot', 1)], 'T3', False, '钛锭'),
    ('SEP_TitaniumPlate', 'Assembler', 6, [('SEP_TitaniumIngot', 3)], [('SEP_TitaniumPlate', 2)], 'T3', False, '钛板'),
    ('SEP_TitaniumAlloyPlate', 'Assembler', 15, [('SEP_TitaniumIngot', 5), ('SEP_ZincMagnesiumAlloyPlate', 5)], [('SEP_TitaniumAlloyPlate', 2)], 'T3', False, '钛合金板(MAM)'),
    ('SEP_TitaniumPipe', 'Assembler', 10, [('SEP_TitaniumPlate', 2), (v('CopperPipe'), 1)], [('SEP_TitaniumPipe', 2)], 'T3', False, '钛管(MAM)'),
    ('SEP_MgHydroxideSlurry', 'Blender', 16, [(v('Stone'), 10), (v('Water'), 100)], [('SEP_MgHydroxideSlurry', 10)], 'T4', False, '氢氧化镁浆液'),
    ('SEP_WashedMgSlurry', 'Refinery', 8, [('SEP_MgHydroxideSlurry', 1), (v('Water'), 16)], [('SEP_WashedMgSlurry', 1)], 'T4', False, '水洗氢氧化镁浆'),
    ('SEP_MgOxidePowder', 'Refinery', 4, [('SEP_WashedMgSlurry', 1)], [('SEP_MgOxidePowder', 1)], 'T4', False, '氧化镁粉'),
    ('SEP_MagnaliumPlate', 'Assembler', 15, [('SEP_MagnesiumIngot', 5), (v('AluminumIngot'), 5)], [('SEP_MagnaliumPlate', 2)], 'T4', False, '镁铝合金板'),
    ('SEP_TitaniumHeatShell', 'Assembler', 15, [('SEP_MgOxidePowder', 5), (v('Biomass'), 1)], [('SEP_TitaniumHeatShell', 2)], 'T4', False, '钛合金耐热外壳'),
    ('SEP_DeepYttriumStabilizingCore', 'Blender', 16, [('SEP_RadiumOre', 5), (v('SulfuricAcid'), 40), (v('Concrete'), 5)], [('SEP_DeepYttriumStabilizingCore', 5)], 'T8', False, '深钇稳定核心'),
    ('SEP_RadiumFuelRod', 'Assembler', 30, [('SEP_DeepYttriumStabilizingCore', 2), (v('Biomass'), 2)], [('SEP_RadiumFuelRod', 1), ('SEP_RadiumWaste', 1)], 'T8', False, '镭燃料棒(副产镭废料)'),
    ('SEP_AlienEnhancedEnergyMatrix', 'Manufacturer', 100, [('SEP_RadiumFuelRod', 10), ('SEP_DeepYttriumStabilizingCore', 10)], [('SEP_AlienEnhancedEnergyMatrix', 1)], 'T8', False, '外星强化能源矩阵'),
    ('SEP_DeepYttriumCrystal', 'Refinery', 12, [('SEP_DeepYttriumOre', 1)], [('SEP_DeepYttriumCrystal', 1)], 'T10', False, '深钇结晶'),
    ('SEP_ZincComposite', 'Manufacturer', 100, [('SEP_ZincPlate', 30), ('SEP_ZincCopperAlloyPlate', 15), ('SEP_ZincWire', 15)], [('SEP_ZincComposite', 1)], 'SpaceP1', False, '锌综合零件'),
    ('SEP_TitaniumComposite', 'Manufacturer', 100, [('SEP_TitaniumPlate', 30), ('SEP_TitaniumAlloyPlate', 15), ('SEP_TitaniumPipe', 10)], [('SEP_TitaniumComposite', 1)], 'SpaceP2', False, '钛综合零件'),
    ('SEP_MagnesiumComposite', 'Manufacturer', 100, [('SEP_MagnaliumPlate', 30), ('SEP_TitaniumHeatShell', 10), ('SEP_MgOxidePowder', 20)], [('SEP_MagnesiumComposite', 1)], 'SpaceP3', False, '镁综合零件'),
    ('SEP_RadiumComposite', 'Manufacturer', 100, [('SEP_RadiumFuelRod', 5), ('SEP_DeepYttriumStabilizingCore', 20), ('SEP_RadiumIngot', 20)], [('SEP_RadiumComposite', 1)], 'SpaceP4', False, '镭综合零件'),
    ('SEP_DeepYttriumComposite', 'Manufacturer', 120, [('SEP_DeepYttriumCrystal', 10), ('SEP_TitaniumAlloyPlate', 10), ('SEP_Stardust', 5), ('SEP_MyceliumCoating', 2)], [('SEP_DeepYttriumComposite', 1)], 'SpaceP5', False, '深钇综合零件'),
    ('SEP_StardustComposite', 'Manufacturer', 120, [('SEP_Stardust', 10), ('SEP_DeepYttriumCrystal', 5), ('SEP_AlienEnhancedEnergyMatrix', 2), ('SEP_MyceliumCoating', 2)], [('SEP_StardustComposite', 1)], 'SpaceP5', False, '星尘综合零件'),
    ('SEP_MyceliumCoating', 'Assembler', 12, [(v('Mycelia'), 2)], [('SEP_MyceliumCoating', 1)], 'T1', False, '菌丝防护涂层'),
    ('SEP_RadiumIngot', 'Smelter', 2, [('SEP_RadiumOre', 1)], [('SEP_RadiumIngot', 1)], 'T8', False, '镭锭'),
    ('SEP_ZincScrew', 'Constructor', 4, [('SEP_ZincPlate', 1)], [('SEP_ZincScrew', 2)], 'T2', False, '锌螺丝'),
    ('SEP_ZincPlateAlloyFrame', 'Assembler', 60, [('SEP_ZincPlate', 10), ('SEP_TitaniumPlate', 10), ('SEP_MagnaliumPlate', 5)], [('SEP_ZincPlateAlloyFrame', 1)], 'T5', False, '锌板镁合金框架'),
    # ---- 缺口定案 ----
    ('SEP_MagnesiumIngot', 'Smelter', 2, [('SEP_MgOxidePowder', 2)], [('SEP_MagnesiumIngot', 1)], 'T4', False, 'G1 镁锭'),
    ('SEP_AlienCore', 'Manufacturer', 100, [('SEP_DeepYttriumCrystal', 10), ('SEP_Stardust', 10), ('SEP_AlienEnhancedEnergyMatrix', 5), ('SEP_RadiumWaste', 5)], [('SEP_AlienCore', 1)], 'T10', False, 'G2 外星核心'),
    ('SEP_TitaniumPowder', 'Constructor', 4, [('SEP_TitaniumSlag', 2)], [('SEP_TitaniumPowder', 2)], 'T3', False, 'G4 钛粉'),
    ('SEP_StardustPowder', 'Constructor', 4, [('SEP_Stardust', 1)], [('SEP_StardustPowder', 2)], 'T10', False, 'G4 星辰粉'),
    # ---- 替代配方（对应 替代配方表，统一 HDD 解锁，本版先全部按 MAM 解锁占位；解锁方式字段 alt_unlock）----
    ('SEP_Alt_AcidWashZinc', 'Refinery', 8, [('SEP_ZincOre', 1), (v('SulfuricAcid'), 16)], [('SEP_WashedZincOre', 1)], 'T1', True, '酸浸锌矿'),
    ('SEP_Alt_CrudeWashZinc', 'Refinery', 6, [('SEP_ZincOre', 1), (v('Water'), 16)], [('SEP_WashedZincOre', 1)], 'T1', True, '粗洗锌矿'),
    ('SEP_Alt_WetZincIngot', 'Blender', 8, [('SEP_WashedZincOre', 2), (v('SulfuricAcid'), 16)], [('SEP_ZincIngot', 3)], 'T1', True, '湿法锌锭'),
    ('SEP_Alt_DirectZincIngot', 'Smelter', 4, [('SEP_WashedZincOre', 2)], [('SEP_ZincIngot', 2)], 'T1', True, '直炼锌锭'),
    ('SEP_Alt_RollZincPlate', 'Assembler', 4, [('SEP_ZincIngot', 2)], [('SEP_ZincPlate', 3)], 'T1', True, '辊压锌板'),
    ('SEP_Alt_CastZincPlate', 'Foundry', 8, [('SEP_ZincIngot', 4)], [('SEP_ZincPlate', 4)], 'T1', True, '铸造锌板'),
    ('SEP_Alt_WetZincDust', 'Constructor', 3, [('SEP_WashedZincOre', 1)], [('SEP_ZincDust', 3)], 'T1', True, '湿法锌粉'),
    ('SEP_Alt_GrindZincDust', 'Constructor', 6, [('SEP_ZincIngot', 2)], [('SEP_ZincDust', 4)], 'T1', True, '研磨锌粉'),
    ('SEP_Alt_PlateZincCopper', 'Assembler', 10, [('SEP_ZincIngot', 3), (v('CopperIngot'), 3)], [('SEP_ZincCopperAlloyPlate', 3)], 'T1', True, '电镀锌铜板'),
    ('SEP_Alt_CastZincCopper', 'Foundry', 12, [('SEP_ZincIngot', 5), (v('CopperIngot'), 5)], [('SEP_ZincCopperAlloyPlate', 4)], 'T1', True, '铸造锌铜板'),
    ('SEP_Alt_CastZincMag', 'Foundry', 10, [('SEP_ZincIngot', 4), ('SEP_MagnesiumIngot', 4)], [('SEP_ZincMagnesiumAlloyPlate', 3)], 'T1', True, '铸造锌镁板'),
    ('SEP_Alt_RollZincMag', 'Assembler', 8, [('SEP_ZincIngot', 3), ('SEP_MagnesiumIngot', 3)], [('SEP_ZincMagnesiumAlloyPlate', 2)], 'T1', True, '辊压锌镁板'),
    ('SEP_Alt_DrawZincWire', 'Constructor', 3, [('SEP_ZincIngot', 1)], [('SEP_ZincWire', 3)], 'T1', True, '拉丝锌线'),
    ('SEP_Alt_TwistZincWire', 'Assembler', 6, [('SEP_ZincIngot', 2)], [('SEP_ZincWire', 4)], 'T1', True, '绞合锌线'),
    ('SEP_Alt_AcidWashTitanium', 'Refinery', 8, [('SEP_TitaniumOre', 1), (v('SulfuricAcid'), 16)], [('SEP_WashedTitaniumOre', 1)], 'T3', True, '酸洗钛矿'),
    ('SEP_Alt_CrudeWashTitanium', 'Refinery', 6, [('SEP_TitaniumOre', 1), (v('Water'), 16)], [('SEP_WashedTitaniumOre', 1)], 'T3', True, '粗洗钛矿'),
    ('SEP_Alt_DirectSlag', 'Blender', 12, [('SEP_WashedTitaniumOre', 3), (v('SulfuricAcid'), 30)], [('SEP_TitaniumSlag', 4)], 'T3', True, '直炼钛渣'),
    ('SEP_Alt_RoastSlag', 'Blender', 10, [('SEP_WashedTitaniumOre', 4)], [('SEP_TitaniumSlag', 5)], 'T3', True, '焙烧钛渣'),
    ('SEP_Alt_ElectroTitaniumIngot', 'Smelter', 2, [('SEP_TitaniumSlag', 1)], [('SEP_TitaniumIngot', 2)], 'T3', True, '电解钛锭'),
    ('SEP_Alt_DirectTitaniumIngot', 'Smelter', 4, [('SEP_TitaniumSlag', 2)], [('SEP_TitaniumIngot', 3)], 'T3', True, '直炼钛锭'),
    ('SEP_Alt_RollTitaniumPlate', 'Assembler', 4, [('SEP_TitaniumIngot', 2)], [('SEP_TitaniumPlate', 3)], 'T3', True, '辊压钛板'),
    ('SEP_Alt_CastTitaniumPlate', 'Foundry', 8, [('SEP_TitaniumIngot', 4)], [('SEP_TitaniumPlate', 4)], 'T3', True, '铸造钛板'),
    ('SEP_Alt_FuseTitaniumAlloy', 'Manufacturer', 15, [('SEP_TitaniumIngot', 4), ('SEP_ZincMagnesiumAlloyPlate', 4)], [('SEP_TitaniumAlloyPlate', 3)], 'T3', True, '聚变钛合金板'),
    ('SEP_Alt_CastTitaniumAlloy', 'Foundry', 12, [('SEP_TitaniumIngot', 5), ('SEP_ZincMagnesiumAlloyPlate', 5)], [('SEP_TitaniumAlloyPlate', 4)], 'T3', True, '铸造钛合金板'),
    ('SEP_Alt_SeamTitaniumPipe', 'Assembler', 8, [('SEP_TitaniumPlate', 1), (v('CopperPipe'), 1)], [('SEP_TitaniumPipe', 3)], 'T3', True, '无缝钛管'),
    ('SEP_Alt_CastTitaniumPipe', 'Foundry', 10, [('SEP_TitaniumPlate', 2), (v('CopperPipe'), 2)], [('SEP_TitaniumPipe', 4)], 'T3', True, '铸造钛管'),
    ('SEP_Alt_DirectMgSlurry', 'Blender', 12, [(v('Stone'), 8), (v('Water'), 100)], [('SEP_MgHydroxideSlurry', 12)], 'T4', True, '直萃镁浆'),
    ('SEP_Alt_ConcMgSlurry', 'Blender', 14, [(v('Stone'), 12), (v('Water'), 100)], [('SEP_MgHydroxideSlurry', 16)], 'T4', True, '浓缩镁浆'),
    ('SEP_Alt_AcidWashMg', 'Refinery', 8, [('SEP_MgHydroxideSlurry', 1), (v('SulfuricAcid'), 16)], [('SEP_WashedMgSlurry', 1)], 'T4', True, '酸洗镁浆'),
    ('SEP_Alt_CrudeWashMg', 'Refinery', 6, [('SEP_MgHydroxideSlurry', 1), (v('Water'), 16)], [('SEP_WashedMgSlurry', 1)], 'T4', True, '粗洗镁浆'),
    ('SEP_Alt_CalcineMgO', 'Foundry', 4, [('SEP_WashedMgSlurry', 1)], [('SEP_MgOxidePowder', 2)], 'T4', True, '煅烧氧化镁'),
    ('SEP_Alt_GrindMgO', 'Refinery', 6, [('SEP_WashedMgSlurry', 2)], [('SEP_MgOxidePowder', 3)], 'T4', True, '研磨氧化镁'),
    ('SEP_Alt_CastMagAlu', 'Foundry', 10, [('SEP_MagnesiumIngot', 4), (v('AluminumIngot'), 4)], [('SEP_MagnaliumPlate', 3)], 'T4', True, '铸造镁铝板'),
    ('SEP_Alt_RollMagAlu', 'Assembler', 8, [('SEP_MagnesiumIngot', 3), (v('AluminumIngot'), 3)], [('SEP_MagnaliumPlate', 2)], 'T4', True, '辊压镁铝板'),
    ('SEP_Alt_CeramicShell', 'Foundry', 10, [('SEP_MgOxidePowder', 4), (v('Mycelia'), 2), (v('Biomass'), 1)], [('SEP_TitaniumHeatShell', 3)], 'T4', True, '陶瓷耐火衬'),
    ('SEP_Alt_WeaveShell', 'Assembler', 8, [('SEP_MgOxidePowder', 3), (v('Mycelia'), 1), (v('Biomass'), 1)], [('SEP_TitaniumHeatShell', 2)], 'T4', True, '编织耐火衬'),
    ('SEP_Alt_DryEncapsulate', 'Assembler', 12, [('SEP_RadiumOre', 3), (v('Concrete'), 5)], [('SEP_DeepYttriumStabilizingCore', 4)], 'T8', True, '干法封装'),
    ('SEP_Alt_RoastEncapsulate', 'Blender', 14, [('SEP_RadiumOre', 8), (v('Concrete'), 5)], [('SEP_DeepYttriumStabilizingCore', 6)], 'T8', True, '焙烧封装'),
    ('SEP_Alt_ConcRadiumRod', 'Assembler', 20, [('SEP_DeepYttriumStabilizingCore', 1), (v('Biomass'), 2)], [('SEP_RadiumFuelRod', 2)], 'T8', True, '浓缩镭棒'),
    ('SEP_Alt_FastRadiumRod', 'Assembler', 24, [('SEP_DeepYttriumStabilizingCore', 2), (v('Biomass'), 2)], [('SEP_RadiumFuelRod', 3)], 'T8', True, '速燃镭棒'),
    ('SEP_Alt_LeanMatrix', 'Manufacturer', 80, [('SEP_RadiumFuelRod', 5), ('SEP_DeepYttriumStabilizingCore', 5)], [('SEP_AlienEnhancedEnergyMatrix', 2)], 'T8', True, '精简能源矩阵'),
    ('SEP_Alt_StrongMatrix', 'Manufacturer', 120, [('SEP_RadiumFuelRod', 8), ('SEP_DeepYttriumStabilizingCore', 8)], [('SEP_AlienEnhancedEnergyMatrix', 3)], 'T8', True, '强效能源矩阵'),
    ('SEP_Alt_ExtractDeepYttrium', 'Refinery', 10, [('SEP_DeepYttriumOre', 1)], [('SEP_DeepYttriumCrystal', 2)], 'T10', True, '萃取深钇'),
    ('SEP_Alt_EnrichDeepYttrium', 'Refinery', 14, [('SEP_DeepYttriumOre', 2)], [('SEP_DeepYttriumCrystal', 3)], 'T10', True, '富集深钇'),
    ('SEP_Alt_LeanZincPart', 'Manufacturer', 80, [('SEP_ZincPlate', 20), ('SEP_ZincCopperAlloyPlate', 10), ('SEP_ZincWire', 10)], [('SEP_ZincComposite', 2)], 'SpaceP1', True, '精简锌零件'),
    ('SEP_Alt_FastZincPart', 'Manufacturer', 60, [('SEP_ZincPlate', 25), ('SEP_ZincCopperAlloyPlate', 12), ('SEP_ZincWire', 12)], [('SEP_ZincComposite', 2)], 'SpaceP1', True, '速造锌零件'),
    ('SEP_Alt_LeanTitaniumPart', 'Manufacturer', 80, [('SEP_TitaniumPlate', 20), ('SEP_TitaniumAlloyPlate', 10), ('SEP_TitaniumPipe', 8)], [('SEP_TitaniumComposite', 2)], 'SpaceP2', True, '精简钛零件'),
    ('SEP_Alt_FastTitaniumPart', 'Manufacturer', 60, [('SEP_TitaniumPlate', 25), ('SEP_TitaniumAlloyPlate', 12), ('SEP_TitaniumPipe', 10)], [('SEP_TitaniumComposite', 2)], 'SpaceP2', True, '速造钛零件'),
    ('SEP_Alt_LeanMagPart', 'Manufacturer', 80, [('SEP_MagnaliumPlate', 20), ('SEP_TitaniumHeatShell', 8), ('SEP_MgOxidePowder', 15)], [('SEP_MagnesiumComposite', 2)], 'SpaceP3', True, '精简镁零件'),
    ('SEP_Alt_FastMagPart', 'Manufacturer', 60, [('SEP_MagnaliumPlate', 25), ('SEP_TitaniumHeatShell', 10), ('SEP_MgOxidePowder', 18)], [('SEP_MagnesiumComposite', 2)], 'SpaceP3', True, '速造镁零件'),
    ('SEP_Alt_LeanRadiumPart', 'Manufacturer', 80, [('SEP_RadiumFuelRod', 4), ('SEP_DeepYttriumStabilizingCore', 15), ('SEP_RadiumIngot', 15)], [('SEP_RadiumComposite', 2)], 'SpaceP4', True, '精简镭零件'),
    ('SEP_Alt_FastRadiumPart', 'Manufacturer', 60, [('SEP_RadiumFuelRod', 5), ('SEP_DeepYttriumStabilizingCore', 18), ('SEP_RadiumIngot', 18)], [('SEP_RadiumComposite', 2)], 'SpaceP4', True, '速造镭零件'),
    ('SEP_Alt_LeanDeepYttriumPart', 'Manufacturer', 100, [('SEP_DeepYttriumCrystal', 8), ('SEP_TitaniumAlloyPlate', 8), ('SEP_Stardust', 4), ('SEP_MyceliumCoating', 2)], [('SEP_DeepYttriumComposite', 2)], 'SpaceP5', True, '精简深钇零件'),
    ('SEP_Alt_FastDeepYttriumPart', 'Manufacturer', 80, [('SEP_DeepYttriumCrystal', 10), ('SEP_TitaniumAlloyPlate', 10), ('SEP_Stardust', 5), ('SEP_MyceliumCoating', 2)], [('SEP_DeepYttriumComposite', 2)], 'SpaceP5', True, '速造深钇零件'),
    ('SEP_Alt_LeanStardustPart', 'Manufacturer', 100, [('SEP_Stardust', 8), ('SEP_DeepYttriumCrystal', 4), ('SEP_AlienEnhancedEnergyMatrix', 2), ('SEP_MyceliumCoating', 2)], [('SEP_StardustComposite', 2)], 'SpaceP5', True, '精简星尘零件'),
    ('SEP_Alt_FastStardustPart', 'Manufacturer', 80, [('SEP_Stardust', 10), ('SEP_DeepYttriumCrystal', 5), ('SEP_AlienEnhancedEnergyMatrix', 3), ('SEP_MyceliumCoating', 2)], [('SEP_StardustComposite', 2)], 'SpaceP5', True, '速造星尘零件'),
    ('SEP_Alt_RichMyceliumCoat', 'Assembler', 8, [(v('Mycelia'), 1)], [('SEP_MyceliumCoating', 2)], 'T1', True, '富集菌丝防护层'),
    ('SEP_Alt_CrudeMyceliumCoat', 'Manufacturer', 15, [(v('Mycelia'), 3)], [('SEP_MyceliumCoating', 2)], 'T1', True, '粗放菌丝防护层'),
]

# ============================================================================
# 3. 六矿资源节点里程碑（放进 HUB，能量碎片解锁，发 100 种子）
#    (Key, Tier, DisplayName, Desc_zh, [NodeKeys], ShardCost, Priority)
# ============================================================================
MINERAL_MILESTONES = [
    ('Zinc',        1,  '资源节点：锌矿',     '解锁锌矿资源节点（三种纯度），并发放 100 个锌矿。', ['SEP_ZincOre'], 1, 3.0),
    ('Titanium',    3,  '资源节点：钛矿',     '解锁钛矿资源节点（三种纯度），并发放 100 个钛矿。', ['SEP_TitaniumOre'], 2, 3.0),
    ('Magnesium',   4,  '资源节点：镁矿',     '解锁镁矿资源节点（三种纯度），并发放 100 个镁矿。', ['SEP_MagnesiumOre'], 2, 3.0),
    ('Radium',      8,  '资源节点：镭矿',     '解锁镭矿资源节点（三种纯度），并发放 100 个镭矿。', ['SEP_RadiumOre'], 3, 3.0),
    ('DeepYttrium', 10, '资源节点：深钇矿',   '解锁深钇矿资源节点（需 Mk.4 开采），并发放 100 个深钇矿。', ['SEP_DeepYttriumOre'], 5, 3.0),
    ('Stardust',    10, '资源节点：星尘',     '解锁星尘（Mk.4 采矿机直接产出），并发放 100 个星尘。', ['SEP_Stardust'], 5, 4.0),
]

# ============================================================================
# 4. MAM 研究分支（4 条；复制 Caterium 骨架）
#    branch: (BranchKey, Tier, BranchName_zh, BranchName_en)
#    nodes:  (NodeIdx, NodeName_zh, [(ing_key,count)...], UnlockRecipeKey)
#    料 key 可为 ITEMS 键或 vanilla:KEY；UnlockRecipeKey 为 RECIPES 的 key。
# ============================================================================
MAM_BRANCHES = {
    'Zinc': (7, '锌研究', 'Zinc Research', [
        (1, '锌矿鉴定', [('SEP_ZincOre', 10)], None),
        (2, '锌粉冶炼', [('SEP_ZincOre', 20)], 'SEP_ZincIngot'),
        (3, '锌线工艺', [('SEP_ZincIngot', 50)], 'SEP_ZincMagnesiumAlloyPlate'),
        (4, '锌板合', [('SEP_ZincIngot', 100), (v('CopperIngot'), 50)], 'SEP_ZincCopperAlloyPlate'),
        (5, '锌导线', [('SEP_ZincMagnesiumAlloyPlate', 20)], 'SEP_ZincWire'),
        (6, '综合矿样箱', [], None),
    ]),
    'Titanium': (7, '钛研究', 'Titanium Research', [
        (1, '钛矿鉴定', [('SEP_TitaniumOre', 10)], None),
        (2, '钛渣（粉末）焙炼', [('SEP_TitaniumOre', 30), (v('SulfuricAcid'), 20)], 'SEP_TitaniumSlag'),
        (3, '钛板压制', [('SEP_TitaniumIngot', 50)], 'SEP_TitaniumPlate'),
        (4, '钛合金板', [('SEP_TitaniumIngot', 30), ('SEP_ZincMagnesiumAlloyPlate', 20)], 'SEP_TitaniumAlloyPlate'),
        (5, '高硬度管', [('SEP_TitaniumPlate', 40), (v('CopperPipe'), 20)], 'SEP_TitaniumPipe'),
        (6, '综合矿样箱', [], None),
    ]),
    'Magnesium': (7, '镁研究', 'Magnesium Research', [
        (1, '海水取样', [(v('Stone'), 10)], None),
        (2, '石灰沉淀', [(v('Stone'), 50)], 'SEP_MgHydroxideSlurry'),
        (3, '提纯成粉', [('SEP_MgOxidePowder', 30)], 'SEP_MgOxidePowder'),
        (4, '轻质合金', [('SEP_MagnesiumIngot', 30), (v('AluminumIngot'), 30)], 'SEP_MagnaliumPlate'),
        (5, '钛合金耐热外壳', [('SEP_MgOxidePowder', 100)], 'SEP_TitaniumHeatShell'),
        (6, '综合矿样箱', [], None),
    ]),
    'Radium': (9, '镭研究', 'Radium Research', [
        (1, '危险取样', [('SEP_RadiumOre', 10)], None),
        (2, '镭酸处理', [('SEP_RadiumOre', 30), (v('SulfuricAcid'), 30), (v('Concrete'), 20)], 'SEP_DeepYttriumStabilizingCore'),
        (3, '燃料棒组装', [('SEP_DeepYttriumStabilizingCore', 20)], 'SEP_RadiumFuelRod'),
        (4, '强化能源耦合', [('SEP_RadiumFuelRod', 5)], 'SEP_AlienEnhancedEnergyMatrix'),
        (5, '余料回收', [], None),
        (6, '综合矿样箱', [], None),
    ]),
}

# ============================================================================
# 5. 太空电梯新增交付项（原版 Phase 1~5 不动，SEP 综合零件融入各阶段）
#    (Phase, ItemKey, Count)  —— 数量走原版实时交付同量级（见已定结论#4）
# ============================================================================
SPACE_ELEVATOR = [
    (1, 'SEP_ZincComposite', 50),
    (2, 'SEP_TitaniumComposite', 1000),
    (3, 'SEP_MagnesiumComposite', 2500),
    (4, 'SEP_RadiumComposite', 500),
    (5, 'SEP_DeepYttriumComposite', 1000),
    (5, 'SEP_StardustComposite', 1000),
    (5, 'SEP_AlienCore', 5),
]


# ============================================================================
# 工具：解析料/产物引用
# ============================================================================
def is_vanilla(ref):
    return ref.startswith('vanilla:')

def vanilla_key(ref):
    return ref.split(':', 1)[1]

def resolve_path(ref):
    """返回物品描述符路径（SEP 物品用 /Script/SEP.USEP_Item_<Key>，原版用 VANILLA 路径）。"""
    if is_vanilla(ref):
        k = vanilla_key(ref)
        if k not in VANILLA:
            raise KeyError('unknown vanilla %s' % ref)
        return VANILLA[k]
    if ref not in ITEMS:
        raise KeyError('unknown item %s' % ref)
    return '/Script/SEP.USEP_Item_%s' % ref

def item_cpp_class(ref):
    """C++ 类名（SEP 物品）。"""
    return 'USEP_Item_%s' % ref

def recipe_cpp_class(key):
    return 'USEP_Recipe_%s' % key


# ============================================================================
# 自测（纯函数，不写文件）—— 判据自带反例
# ============================================================================
def selftest():
    errors = []
    warnings = []

    # 1) 所有配方引用必须指向已知物品或已知原版
    valid = set(ITEMS.keys()) | set('vanilla:' + k for k in VANILLA.keys())
    for (key, mach, dur, ings, prods, tier, is_alt, note) in RECIPES:
        if key in ITEMS:
            pass
        if mach not in MACHINES:
            errors.append('recipe %s: unknown machine %s' % (key, mach))
        for (ik, cnt) in ings:
            if ik not in valid:
                errors.append('recipe %s: unknown ingredient %s' % (key, ik))
            if cnt <= 0:
                errors.append('recipe %s: ingredient %s count %d' % (key, ik, cnt))
        for (pk, cnt) in prods:
            if pk not in valid:
                errors.append('recipe %s: unknown product %s' % (key, pk))
            if cnt <= 0:
                errors.append('recipe %s: product %s count %d' % (key, pk, cnt))
        if dur <= 0:
            errors.append('recipe %s: duration %d' % (key, dur))

    # 2) 无重名 class
    classes = {}
    for k in ITEMS:
        classes.setdefault(item_cpp_class(k), []).append('item:' + k)
    for (key, *_rest) in RECIPES:
        classes.setdefault(recipe_cpp_class(key), []).append('recipe:' + key)
    for cls, owners in classes.items():
        if len(owners) > 1:
            errors.append('duplicate class %s -> %s' % (cls, owners))

    # 3) 里程碑 / MAM / 太空电梯引用必须指向已知物品
    for (mk, tier, name, desc, nodes, cost, prio) in MINERAL_MILESTONES:
        for nk in nodes:
            if nk not in ITEMS:
                errors.append('milestone %s: unknown node %s' % (mk, nk))
    for bk, (tier, bz, be, nodes) in MAM_BRANCHES.items():
        for (idx, nname, ings, unlock) in nodes:
            for (ik, cnt) in ings:
                if ik not in valid:
                    errors.append('MAM %s node %d: unknown ingredient %s' % (bk, idx, ik))
            if unlock is not None and unlock not in dict((r[0], r) for r in RECIPES):
                errors.append('MAM %s node %d: unknown unlock recipe %s' % (bk, idx, unlock))
    for (phase, item, cnt) in SPACE_ELEVATOR:
        if item not in ITEMS:
            errors.append('space elevator: unknown item %s' % item)
        if cnt <= 0:
            errors.append('space elevator: %s count %d' % (item, cnt))

    # 4) 路径解析全部可解析（反例：乱填必炸）
    for (key, mach, dur, ings, prods, tier, is_alt, note) in RECIPES:
        try:
            for (ik, _) in ings:
                resolve_path(ik)
            for (pk, _) in prods:
                resolve_path(pk)
        except KeyError as e:
            errors.append('recipe %s resolve: %s' % (key, e))
    for p in MACHINES.values():
        if not p.startswith('/Game/') or not p.endswith('_C'):
            errors.append('machine path malformed: %s' % p)

    # 5) 反例：故意坏数据应被拦（自证，不计入正式错误）
    try:
        resolve_path('vanilla:NotExists')
        errors.append('SELFTEST-BROKEN: vanilla NotExists should fail')
    except KeyError:
        pass
    try:
        resolve_path('SEP_NoSuchItem')
        errors.append('SELFTEST-BROKEN: SEP_NoSuchItem should fail')
    except KeyError:
        pass

    print('[selftest] items=%d recipes=%d milestones=%d MAMbranches=%d spaceItems=%d'
          % (len(ITEMS), len(RECIPES), len(MINERAL_MILESTONES), len(MAM_BRANCHES), len(SPACE_ELEVATOR)))
    if errors:
        print('[selftest] FAIL %d error(s):' % len(errors))
        for e in errors:
            print('  - ' + e)
        return False
    print('[selftest] PASS')
    return True


# ============================================================================
# C++ 生成
# ============================================================================
def cpp_str(s):
    """转义 C++ 字符串字面量里的反斜杠/引号。"""
    return s.replace('\\', '\\\\').replace('"', '\\"')

def emit_items(out_dir):
    h = []
    h.append('// GENERATED by gen_sep_six_minerals.py -- DO NOT EDIT BY HAND')
    h.append('#pragma once')
    h.append('#include "CoreMinimal.h"')
    h.append('#include "Resources/FGItemDescriptor.h"')
    h.append('#include "Resources/FGResourceDescriptor.h"')
    h.append('#include "FGItemDescriptor.h"')
    h.append('#include "FGFluidDescriptor.h"')
    h.append('#include "SEPNodeResourceDescriptors.h"')
    h.append('')
    h.append('// 所有六矿新物品描述符类。矿石/资源继承 UFGResourceDescriptor，')
    h.append('// 流体继承 FGFluidDescriptor，其余继承 UFGItemDescriptor。')
    h.append('// 图标/网格/传送带索引在 SEPConfigureSixMineralItems() 里借原版同类物品补齐。')
    h.append('')

    cpp = []
    cpp.append('// GENERATED by gen_sep_six_minerals.py -- DO NOT EDIT BY HAND')
    cpp.append('#include "SEPSixMineralsItems.h"')
    cpp.append('#include "SEPLocalize.h"')
    cpp.append('#include "Engine/Texture2D.h"')
    cpp.append('#include "Resources/FGItemDescriptor.h"')
    cpp.append('#include "UObject/UObjectGlobals.h"')
    cpp.append('#include "UObject/UnrealType.h"')
    cpp.append('#include "FGConveyorChainSubsystem.h"')
    cpp.append('#include "FGRecipeManager.h"')
    cpp.append('#include "FGConveyorItemSubSystem.h"')
    cpp.append('#include "Engine/World.h"')
    cpp.append('')
    cpp.append('DEFINE_LOG_CATEGORY_STATIC(LogSEPSixMin, Log, All);')
    cpp.append('')
    cpp.append('namespace {')
    # 兄弟路径表
    cpp.append('    const TCHAR* GSixMinSiblingPath(const FString& Key)')
    cpp.append('    {')
    cpp.append('        static const TMap<FString, FString> M = []()')
    cpp.append('        {')
    cpp.append('            TMap<FString, FString> T;')
    for k, (zh, en, base, sib, form, stack, energy, dz, de) in ITEMS.items():
        cpp.append('            T.Add(TEXT("%s"), TEXT("%s"));\n' % (k, cpp_str(VANILLA[sib])))
    cpp.append('            return T;')
    cpp.append('        }();')
    cpp.append('        const FString* P = M.Find(Key);')
    cpp.append('        return P ? **P : TEXT("");')
    cpp.append('    }')
    cpp.append('')
    cpp.append('    int32 GWriteInt(UClass* Cls, const TCHAR* Name, int32 V)')
    cpp.append('    {')
    cpp.append('        FIntProperty* P = FindFProperty<FIntProperty>(Cls, Name);')
    cpp.append('        UObject* CDO = Cls ? Cls->GetDefaultObject() : nullptr;')
    cpp.append('        if (!P || !CDO) return -9999;')
    cpp.append('        const int32 Old = P->GetPropertyValue_InContainer(CDO);')
    cpp.append('        P->SetPropertyValue_InContainer(CDO, V);')
    cpp.append('        return Old;')
    cpp.append('    }')
    cpp.append('    int32 GSixMinReadInt(UClass* Cls, const TCHAR* Name)')
    cpp.append('    {')
    cpp.append('        FIntProperty* P = FindFProperty<FIntProperty>(Cls, Name);')
    cpp.append('        UObject* CDO = Cls ? Cls->GetDefaultObject() : nullptr;')
    cpp.append('        return (P && CDO) ? P->GetPropertyValue_InContainer(CDO) : -9999;')
    cpp.append('    }')
    cpp.append('    void GSixMinAdoptObject(UClass* DstCls, UClass* SrcCls, const TCHAR* Name)')
    cpp.append('    {')
    cpp.append('        FObjectProperty* Dst = FindFProperty<FObjectProperty>(DstCls, Name);')
    cpp.append('        FObjectProperty* Src = FindFProperty<FObjectProperty>(SrcCls, Name);')
    cpp.append('        UObject* DstCDO = DstCls ? DstCls->GetDefaultObject() : nullptr;')
    cpp.append('        UObject* SrcCDO = SrcCls ? SrcCls->GetDefaultObject() : nullptr;')
    cpp.append('        if (!Dst || !Src || !DstCDO || !SrcCDO) return;')
    cpp.append('        UObject* V = Src->GetObjectPropertyValue_InContainer(SrcCDO);')
    cpp.append('        Dst->SetObjectPropertyValue_InContainer(DstCDO, V);')
    cpp.append('    }')
    cpp.append('    bool GSixMinAppendClass(UObject* Owner, const TCHAR* PropName, UClass* Cls)')
    cpp.append('    {')
    cpp.append('        if (!Owner || !Cls) return false;')
    cpp.append('        FArrayProperty* Arr = FindFProperty<FArrayProperty>(Owner->GetClass(), PropName);')
    cpp.append('        FClassProperty* Inner = Arr ? CastField<FClassProperty>(Arr->Inner) : nullptr;')
    cpp.append('        if (!Arr || !Inner) return false;')
    cpp.append('        void* Ptr = Arr->ContainerPtrToValuePtr<void>(Owner);')
    cpp.append('        FScriptArrayHelper H(Arr, Ptr);')
    cpp.append('        for (int32 i = 0; i < H.Num(); ++i)')
    cpp.append('            if (Inner->GetObjectPropertyValue(H.GetRawPtr(i)) == Cls) return false;')
    cpp.append('        const int32 Ni = H.AddValue();')
    cpp.append('        Inner->SetObjectPropertyValue(H.GetRawPtr(Ni), Cls);')
    cpp.append('        return true;')
    cpp.append('    }')
    # 借兄弟数据
    cpp.append('    void GAdopt(UClass* OurCls, const FString& SiblingPath)')
    cpp.append('    {')
    cpp.append('        if (!OurCls || SiblingPath.IsEmpty()) return;')
    cpp.append('        UClass* Src = LoadClass<UObject>(nullptr, *SiblingPath, nullptr, LOAD_NoWarn);')
    cpp.append('        if (!Src) return;')
    cpp.append('        // 堆叠上限：跟随兄弟（拿不到用 100）')
    cpp.append('        const int32 SrcStack = GSixMinReadInt(Src, TEXT("mCachedStackSize"));')
    cpp.append('        const int32 Want = (SrcStack > 0) ? SrcStack : 100;')
    cpp.append('        GWriteInt(OurCls, TEXT("mCachedStackSize"), Want);')
    cpp.append('        // 图标')
    cpp.append('        if (UTexture2D* S = UFGItemDescriptor::GetSmallIcon(Src))')
    cpp.append('            UFGItemDescriptor::SetSmallIcon(OurCls, S);')
    cpp.append('        if (UTexture2D* B = UFGItemDescriptor::GetBigIcon(Src))')
    cpp.append('            UFGItemDescriptor::SetBigIcon(OurCls, B);')
    cpp.append('        // 传送带索引/网格（仅固体；流体无网格）')
    cpp.append('        if (UFGItemDescriptor* SrcCDO = Cast<UFGItemDescriptor>(Src->GetDefaultObject()))')
    cpp.append('        {')
    cpp.append('            const int32 Idx = SrcCDO->GetConveyorRendererItemIndex();')
    cpp.append('            if (Idx >= 0) GWriteInt(OurCls, TEXT("mItemIndex"), Idx);')
    cpp.append('            GSixMinAdoptObject(OurCls, Src, TEXT("mConveyorMesh"));')
    cpp.append('        }')
    cpp.append('    }')
    cpp.append('} // namespace')
    cpp.append('')

    # 类声明 + 构造
    for k, (zh, en, base, sib, form, stack, energy, dz, de) in ITEMS.items():
        cls = item_cpp_class(k)
        base_cls = 'UFGResourceDescriptor' if base == 'ore' else ('FGFluidDescriptor' if base == 'fluid' else 'UFGItemDescriptor')
        h.append('UCLASS()')
        h.append('class %s : public %s' % (cls, base_cls))
        h.append('{')
        h.append('    GENERATED_BODY()')
        h.append('public:')
        h.append('    %s();' % cls)
        h.append('};')
        h.append('')
        cpp.append('%s::%s()' % (cls, cls))
        cpp.append('{')
        cpp.append('    mUseDisplayNameAndDescription = true;')
        cpp.append('    mDisplayName = SEPSepLocalize(TEXT("%s"), TEXT("%s"));\n' % (cpp_str(zh), cpp_str(en)))
        cpp.append('    mAbbreviatedDisplayName = mDisplayName;')
        cpp.append('    mDescription = SEPSepLocalize(TEXT("%s"), TEXT("%s"));\n' % (cpp_str(dz), cpp_str(de)))
        form_enum = 'RF_LIQUID' if form == 'fluid' else 'RF_SOLID'
        cpp.append('    mForm = EResourceForm::%s;' % form_enum)
        stack_enum = {100: 'SS_MEDIUM', 200: 'SS_LARGE', 500: 'SS_HUGE'}[stack]
        cpp.append('    mStackSize = EStackSize::%s;' % stack_enum)
        cpp.append('    mEnergyValue = %.1ff;' % energy)
        cpp.append('}')
        cpp.append('')

    # 清单 + 配置
    h.append('const TArray<UClass*>& SEPSixMineralItemClasses();')
    h.append('void SEPConfigureSixMineralItems();')
    h.append('// 借图标/注册进原版各系统的总入口（WorldBeginPlay 时重试调用，就绪后返回 true）')
    h.append('bool SEPRegisterSixMineralItemsInVanillaSystems(UWorld* World);')
    h.append('')

    cpp.append('const TArray<UClass*>& SEPSixMineralItemClasses()')
    cpp.append('{')
    cpp.append('    static TArray<UClass*> List = {')
    for k in ITEMS:
        cpp.append('        %s::StaticClass(),' % item_cpp_class(k))
    cpp.append('    };')
    cpp.append('    return List;')
    cpp.append('}')
    cpp.append('')
    cpp.append('void SEPConfigureSixMineralItems()')
    cpp.append('{')
    cpp.append('    for (UClass* Cls : SEPSixMineralItemClasses())')
    cpp.append('    {')
    cpp.append('        FString Key = Cls->GetName().Replace(TEXT("USEP_Item_"), TEXT(""));')
    cpp.append('        GAdopt(Cls, GSixMinSiblingPath(Key));')
    cpp.append('    }')
    cpp.append('}')
    cpp.append('')
    # 传送带钩子 + 注册
    cpp.append('namespace {')
    cpp.append('    void GSixMinGatherConveyorItems(UWorld* /*W*/, TSet<TSubclassOf<UFGItemDescriptor>>& Out)')
    cpp.append('    {')
    cpp.append('        for (UClass* C : SEPSixMineralItemClasses())')
    cpp.append('        {')
    cpp.append('            if (Cast<FGFluidDescriptor>(C)) continue;  // 流体走管道，不进传送带')
    cpp.append('            Out.Add(C);')
    cpp.append('        }')
    cpp.append('    }')
    cpp.append('}')
    cpp.append('')
    cpp.append('bool SEPRegisterSixMineralItemsInVanillaSystems(UWorld* World)')
    cpp.append('{')
    cpp.append('    static bool GBound = false;')
    cpp.append('    if (!GBound)')
    cpp.append('    {')
    cpp.append('        GBound = true;')
    cpp.append('        AFGConveyorChainSubsystem::GetAdditionalItemDescriptors.AddStatic(&GSixMinGatherConveyorItems);')
    cpp.append('    }')
    cpp.append('    AFGRecipeManager* RM = World ? AFGRecipeManager::Get(World) : nullptr;')
    cpp.append('    AFGConveyorChainSubsystem* Chain = World ? AFGConveyorChainSubsystem::Get(World) : nullptr;')
    cpp.append('    AFGConveyorItemSubsystem* Renderer = World ? AFGConveyorItemSubsystem::Get(World) : nullptr;')
    cpp.append('    constexpr int32 GReady = 50;')
    cpp.append('    const int32 Mc = RM ? RM->GetAllItemDescriptors().Num() : -1;')
    cpp.append('    const bool bReady = (Mc >= GReady);')
    cpp.append('    bool bAllGood = true;')
    cpp.append('    for (UClass* Cls : SEPSixMineralItemClasses())')
    cpp.append('    {')
    cpp.append('        if (RM && bReady) GSixMinAppendClass(RM, TEXT("mAllItemDescriptors"), Cls);')
    cpp.append('        int32 Idx = Chain ? Chain->GetIndexOfItemDescClass(Cls) : -1;')
    cpp.append('        static int32 GRebuilds = 0;')
    cpp.append('        if (Chain && Idx < 0 && GRebuilds < 3)')
    cpp.append('        {')
    cpp.append('            ++GRebuilds;')
    cpp.append('            Chain->BuildItemDescriptorRepArray();')
    cpp.append('            Idx = Chain->GetIndexOfItemDescClass(Cls);')
    cpp.append('        }')
    cpp.append('        const int32 Known = Renderer ? (Renderer->IsKnown(Cls) ? 1 : 0) : -1;')
    cpp.append('        if (!bReady || Idx < 0 || Known != 1) bAllGood = false;')
    cpp.append('        UE_LOG(LogSEPSixMin, Warning, TEXT("[SEPSixMin] %s conveyorIdx=%d known=%d stack=%d"),')
    cpp.append('            *Cls->GetName(), Idx, Known,')
    cpp.append('            UFGItemDescriptor::GetStackSize(TSubclassOf<UFGItemDescriptor>(Cls)));')
    cpp.append('    }')
    cpp.append('    return bAllGood;')
    cpp.append('}')
    cpp.append('')

    with open(os.path.join(out_dir, 'SEPSixMineralsItems.h'), 'w', encoding='utf-8') as f:
        f.write('\n'.join(h))
    with open(os.path.join(out_dir, 'SEPSixMineralsItems.cpp'), 'w', encoding='utf-8') as f:
        f.write('\n'.join(cpp))
    print('[emit] items -> SEPSixMineralsItems.h/.cpp')


def emit_recipes(out_dir):
    h = []
    h.append('// GENERATED by gen_sep_six_minerals.py -- DO NOT EDIT BY HAND')
    h.append('#pragma once')
    h.append('#include "CoreMinimal.h"')
    h.append('#include "FGRecipe.h"')
    h.append('#include "FGItemDescriptor.h"')
    h.append('#include "SEPSixMineralsItems.h"')
    h.append('')
    h.append('const TArray<TSubclassOf<UFGRecipe>>& SEPSixMineralRecipeClasses();')
    h.append('void SEPConfigureSixMineralRecipes();')
    h.append('// 把全部六矿配方加进原版可用列表（里程碑/MAM 解锁后由建造枪/机器识别）')
    h.append('int32 SEPSepUnlockAllSixMineralRecipes(UWorld* World);')
    h.append('')

    cpp = []
    cpp.append('// GENERATED by gen_sep_six_minerals.py -- DO NOT EDIT BY HAND')
    cpp.append('#include "SEPSixMineralsRecipes.h"')
    cpp.append('#include "SEPSixMineralsItems.h"')
    cpp.append('#include "UObject/UObjectGlobals.h"')
    cpp.append('#include "FGRecipeManager.h"')
    cpp.append('#include "Engine/World.h"')
    cpp.append('#include "SEPLocalize.h"')
    cpp.append('')
    cpp.append('DEFINE_LOG_CATEGORY_STATIC(LogSEPSixRec, Log, All);')
    cpp.append('')

    for (key, mach, dur, ings, prods, tier, is_alt, note) in RECIPES:
        cls = recipe_cpp_class(key)
        h.append('UCLASS()')
        h.append('class %s : public UFGRecipe' % cls)
        h.append('{')
        h.append('    GENERATED_BODY()')
        h.append('public:')
        h.append('    %s();' % cls)
        h.append('};')
        h.append('')
        cpp.append('%s::%s()' % (cls, cls))
        cpp.append('{')
        cpp.append('    mManufactoringDuration = %.1ff;' % float(dur))
        cpp.append('    mManualManufacturingMultiplier = 1.f;')
        cpp.append('    mDisplayNameOverride = true;')
        cpp.append('    mDisplayName = SEPSepLocalize(TEXT("%s"), TEXT("%s"));\n' % (cpp_str(note), cpp_str(note)))
        # ingredients
        cpp.append('    mIngredients.Reset();')
        for (ik, cnt) in ings:
            path = resolve_path(ik)
            cpp.append('    { UClass* C = LoadClass<UObject>(nullptr, TEXT("%s"), nullptr, LOAD_NoWarn);' % cpp_str(path))
            cpp.append('      if (C) mIngredients.Add(FItemAmount(C, %d)); }' % cnt)
        # products
        cpp.append('    mProduct.Reset();')
        for (pk, cnt) in prods:
            path = resolve_path(pk)
            cpp.append('    { UClass* C = LoadClass<UObject>(nullptr, TEXT("%s"), nullptr, LOAD_NoWarn);' % cpp_str(path))
            cpp.append('      if (C) mProduct.Add(FItemAmount(C, %d)); }' % cnt)
        # producedIn
        cpp.append('    mProducedIn.Reset();')
        cpp.append('    mProducedIn.Add(TSoftClassPtr<UObject>(FSoftObjectPath(TEXT("%s"))));' % cpp_str(MACHINES[mach]))
        cpp.append('}')
        cpp.append('')

    h.append('')
    cpp.append('const TArray<TSubclassOf<UFGRecipe>>& SEPSixMineralRecipeClasses()')
    cpp.append('{')
    cpp.append('    static TArray<TSubclassOf<UFGRecipe>> List = {')
    for (key, *_r) in RECIPES:
        cpp.append('        %s::StaticClass(),' % recipe_cpp_class(key))
    cpp.append('    };')
    cpp.append('    return List;')
    cpp.append('}')
    cpp.append('')
    cpp.append('void SEPConfigureSixMineralRecipes()')
    cpp.append('{')
    cpp.append('    // 配方 CDO 在构造期已填好（见各构造函数）。此函数保留给未来扩展。')
    cpp.append('    UE_LOG(LogSEPSixRec, Warning, TEXT("[SEPSixRec] configured %d recipe(s)"), SEPSixMineralRecipeClasses().Num());')
    cpp.append('}')
    cpp.append('')
    cpp.append('int32 SEPSepUnlockAllSixMineralRecipes(UWorld* World)')
    cpp.append('{')
    cpp.append('    AFGRecipeManager* RM = World ? AFGRecipeManager::Get(World) : nullptr;')
    cpp.append('    if (!RM) { UE_LOG(LogSEPSixRec, Warning, TEXT("[SEPSixRec] recipe manager null")); return 0; }')
    cpp.append('    int32 Added = 0;')
    cpp.append('    for (const TSubclassOf<UFGRecipe>& R : SEPSixMineralRecipeClasses())')
    cpp.append('    {')
    cpp.append('        RM->AddAvailableRecipe(R);')
    cpp.append('        if (RM->IsRecipeAvailable(R)) ++Added;')
    cpp.append('    }')
    cpp.append('    UE_LOG(LogSEPSixRec, Warning, TEXT("[SEPSixRec] unlocked %d/%d recipe(s)"), Added, SEPSixMineralRecipeClasses().Num());')
    cpp.append('    return Added;')
    cpp.append('}')

    with open(os.path.join(out_dir, 'SEPSixMineralsRecipes.h'), 'w', encoding='utf-8') as f:
        f.write('\n'.join(h))
    with open(os.path.join(out_dir, 'SEPSixMineralsRecipes.cpp'), 'w', encoding='utf-8') as f:
        f.write('\n'.join(cpp))
    print('[emit] recipes -> SEPSixMineralsRecipes.h/.cpp')


def emit_milestones(out_dir):
    h = []
    h.append('// GENERATED by gen_sep_six_minerals.py -- DO NOT EDIT BY HAND')
    h.append('#pragma once')
    h.append('#include "CoreMinimal.h"')
    h.append('#include "SEPMilestones.h"')
    h.append('')
    h.append('// 六矿资源节点里程碑类（构造只记 Key，数据在 SEPConfigureMilestone 里填，')
    h.append('// 复用 USEPSepMilestoneSchematic 的机制）。')
    for (mk, tier, name, desc, nodes, cost, prio) in MINERAL_MILESTONES:
        cls = 'USEPSepMilestone_%s' % mk
        h.append('UCLASS()')
        h.append('class %s : public USEPSepMilestoneSchematic' % cls)
        h.append('{')
        h.append('    GENERATED_BODY()')
        h.append('public:')
        h.append('    %s();' % cls)
        h.append('};')
        h.append('')
    h.append('const TArray<TSubclassOf<UFGSchematic>>& SEPSixMineralMilestoneClasses();')
    h.append('')

    cpp = []
    cpp.append('// GENERATED by gen_sep_six_minerals.py -- DO NOT EDIT BY HAND')
    cpp.append('#include "SEPSixMineralsMilestones.h"')
    cpp.append('')
    for (mk, tier, name, desc, nodes, cost, prio) in MINERAL_MILESTONES:
        cls = 'USEPSepMilestone_%s' % mk
        cpp.append('%s::%s() { SEPMilestoneKey = FName(TEXT("%s")); }' % (cls, cls, mk))
        cpp.append('')
    cpp.append('const TArray<TSubclassOf<UFGSchematic>>& SEPSixMineralMilestoneClasses()')
    cpp.append('{')
    cpp.append('    static TArray<TSubclassOf<UFGSchematic>> List = {')
    for (mk, *_x) in MINERAL_MILESTONES:
        cpp.append('        USEPSepMilestone_%s::StaticClass(),' % mk)
    cpp.append('    };')
    cpp.append('    return List;')
    cpp.append('}')

    with open(os.path.join(out_dir, 'SEPSixMineralsMilestones.h'), 'w', encoding='utf-8') as f:
        f.write('\n'.join(h))
    with open(os.path.join(out_dir, 'SEPSixMineralsMilestones.cpp'), 'w', encoding='utf-8') as f:
        f.write('\n'.join(cpp))
    print('[emit] milestones -> SEPSixMineralsMilestones.h/.cpp')


def emit_mam(out_dir):
    h = []
    h.append('// GENERATED by gen_sep_six_minerals.py -- DO NOT EDIT BY HAND')
    h.append('#pragma once')
    h.append('#include "CoreMinimal.h"')
    h.append('#include "FGSchematic.h"')
    h.append('#include "SEPSixMineralsItems.h"')
    h.append('')
    h.append('// MAM 研究分支（4 条：锌/钛/镁/镭）。每条 6 个节点。')
    h.append('// 实现：每条分支 = 一个 UFGSchematic(研究)，节点 = 子研究 schematic，')
    h.append('// 节点的「交付材料」作为研究花费，「解锁效果」作为解锁的配方。')
    h.append('// 注：MAM 节点需要挂进原版研究树资产才能被 HDD 随机抽中；本实现先把')
    h.append('// schematic 注册进 mSchematics，供 SML 并表，并解锁对应配方（需游戏内实测）。')
    h.append('')
    h.append('const TArray<TSubclassOf<UFGSchematic>>& SEPSixMineralMAMClasses();')
    h.append('void SEPConfigureSixMineralMAM();')
    h.append('')
    # 为每个分支的每个节点生成一个类
    for bk, (tier, bz, be, nodes) in MAM_BRANCHES.items():
        for (idx, nname, ings, unlock) in nodes:
            cls = 'USEPSepMAM_%s_%d' % (bk, idx)
            h.append('UCLASS()')
            h.append('class %s : public UFGSchematic' % cls)
            h.append('{')
            h.append('    GENERATED_BODY()')
            h.append('public:')
            h.append('    %s();' % cls)
            h.append('};')
            h.append('')
    h.append('')

    cpp = []
    cpp.append('// GENERATED by gen_sep_six_minerals.py -- DO NOT EDIT BY HAND')
    cpp.append('#include "SEPSixMineralsMAM.h"')
    cpp.append('#include "SEPSixMineralsRecipes.h"')
    cpp.append('#include "UObject/UObjectGlobals.h"')
    cpp.append('#include "Unlocks/FGUnlockRecipe.h"')
    cpp.append('#include "SEPLocalize.h"')
    cpp.append('')
    cpp.append('DEFINE_LOG_CATEGORY_STATIC(LogSEPSixMAM, Log, All);')
    cpp.append('')

    all_classes = []
    for bk, (tier, bz, be, nodes) in MAM_BRANCHES.items():
        for (idx, nname, ings, unlock) in nodes:
            cls = 'USEPSepMAM_%s_%d' % (bk, idx)
            all_classes.append(cls)
            cpp.append('%s::%s()' % (cls, cls))
            cpp.append('{')
            cpp.append('    mType = ESchematicType::EST_ResourceResearch;')  # research type
            cpp.append('    mTechTier = %s;' % tier)  # 占位，实际由 MAM 树管理
            cpp.append('    mDisplayName = SEPSepLocalize(TEXT("%s"), TEXT("%s"));\n' % (cpp_str(nname), cpp_str(nname)))
            cpp.append('    mMenuPriority = 0.f;')
            cpp.append('    mIsPlayerSpecific = false;')
            cpp.append('    mTimeToComplete = 0.f;')
            # 花费：节点交付材料
            cpp.append('    mCost.Reset();')
            for (ik, cnt) in ings:
                path = resolve_path(ik)
                cpp.append('    { UClass* C = LoadClass<UObject>(nullptr, TEXT("%s"), nullptr, LOAD_NoWarn);' % cpp_str(path))
                cpp.append('      if (C) mCost.Add(FItemAmount(C, %d)); }' % cnt)
            # 解锁：对应配方
            if unlock is not None:
                cpp.append('    { UFGUnlockRecipe* UR = NewObject<UFGUnlockRecipe>(this);')
                cpp.append('      UR->mRecipes.Add(%s::StaticClass());' % recipe_cpp_class(unlock))
                cpp.append('      mUnlocks.Add(UR); }')
            cpp.append('}')
            cpp.append('')

    cpp.append('const TArray<TSubclassOf<UFGSchematic>>& SEPSixMineralMAMClasses()')
    cpp.append('{')
    cpp.append('    static TArray<TSubclassOf<UFGSchematic>> List = {')
    for cls in all_classes:
        cpp.append('        %s::StaticClass(),' % cls)
    cpp.append('    };')
    cpp.append('    return List;')
    cpp.append('}')
    cpp.append('')
    cpp.append('void SEPConfigureSixMineralMAM()')
    cpp.append('{')
    cpp.append('    UE_LOG(LogSEPSixMAM, Warning, TEXT("[SEPSixMAM] configured %d MAM node(s)"), SEPSixMineralMAMClasses().Num());')
    cpp.append('}')

    with open(os.path.join(out_dir, 'SEPSixMineralsMAM.h'), 'w', encoding='utf-8') as f:
        f.write('\n'.join(h))
    with open(os.path.join(out_dir, 'SEPSixMineralsMAM.cpp'), 'w', encoding='utf-8') as f:
        f.write('\n'.join(cpp))
    print('[emit] MAM -> SEPSixMineralsMAM.h/.cpp')


def emit_space_elevator(out_dir):
    h = []
    h.append('// GENERATED by gen_sep_six_minerals.py -- DO NOT EDIT BY HAND')
    h.append('#pragma once')
    h.append('#include "CoreMinimal.h"')
    h.append('// 太空电梯新增交付项：原版 Phase 1~5 不动，SEP 综合零件融入各阶段。')
    h.append('// SEPGetSpaceElevatorDeliverables() 返回 (Phase, ItemClass, Count) 列表，')
    h.append('// 由 WorldModule 在游戏启动时挂进太空电梯交付表（需游戏内实测确认挂钩点）。')
    h.append('')
    h.append('struct FSEPSpaceElevatorDelivery { int32 Phase; TSubclassOf<UFGItemDescriptor> Item; int32 Count; };')
    h.append('const TArray<FSEPSpaceElevatorDelivery>& SEPSixMineralSpaceElevatorDeliveries();')
    h.append('')

    cpp = []
    cpp.append('// GENERATED by gen_sep_six_minerals.py -- DO NOT EDIT BY HAND')
    cpp.append('#include "SEPSixMineralsSpaceElevator.h"')
    cpp.append('#include "SEPSixMineralsItems.h"')
    cpp.append('#include "UObject/UObjectGlobals.h"')
    cpp.append('')
    cpp.append('const TArray<FSEPSpaceElevatorDelivery>& SEPSixMineralSpaceElevatorDeliveries()')
    cpp.append('{')
    cpp.append('    static TArray<FSEPSpaceElevatorDelivery> List = {')
    for (phase, item, cnt) in SPACE_ELEVATOR:
        cls = item_cpp_class(item)
        cpp.append('        { %d, %s::StaticClass(), %d },' % (phase, cls, cnt))
    cpp.append('    };')
    cpp.append('    return List;')
    cpp.append('}')

    with open(os.path.join(out_dir, 'SEPSixMineralsSpaceElevator.h'), 'w', encoding='utf-8') as f:
        f.write('\n'.join(h))
    with open(os.path.join(out_dir, 'SEPSixMineralsSpaceElevator.cpp'), 'w', encoding='utf-8') as f:
        f.write('\n'.join(cpp))
    print('[emit] space elevator -> SEPSixMineralsSpaceElevator.h/.cpp')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--selftest', action='store_true')
    ap.add_argument('--emit', default='ALL', help='comma list: ITEMS,RECIPES,MILESTONES,MAM,SPACE')
    ap.add_argument('--out', default=None, help='output dir (default: ../Source/SEP next to this script)')
    args = ap.parse_args()

    if args.selftest:
        ok = selftest()
        sys.exit(0 if ok else 1)

    out = args.out
    if out is None:
        out = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', 'Source', 'SEP'))
    if not os.path.isdir(out):
        print('output dir missing: %s' % out)
        sys.exit(1)

    emit_set = set(x.strip().upper() for x in args.emit.split(','))
    if 'ALL' in emit_set:
        emit_set = {'ITEMS', 'RECIPES', 'MILESTONES', 'MAM', 'SPACE'}

    if 'ITEMS' in emit_set:
        emit_items(out)
    if 'RECIPES' in emit_set:
        emit_recipes(out)
    if 'MILESTONES' in emit_set:
        emit_milestones(out)
    if 'MAM' in emit_set:
        emit_mam(out)
    if 'SPACE' in emit_set:
        emit_space_elevator(out)
    print('[done] emitted to %s' % out)


if __name__ == '__main__':
    main()
