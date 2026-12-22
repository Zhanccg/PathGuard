# -*- coding: utf-8 -*-
"""
PathGuard2 视障辅助出行指令数据集生成器
- 读取 dataset/scene.json（场景地点表），按 8 个类别生成 2500 条指令-答案对
- 输出 dataset/all.jsonl、train.jsonl / val.jsonl / test.jsonl（8:1:1 分层划分）、instruction.txt、stats.json
- 固定随机种子，可复现；不依赖第三方库
用法: python build_dataset.py
"""
import json
import os
import random
import re
from collections import Counter, OrderedDict

BASE = os.path.dirname(os.path.abspath(__file__))
SEED = 42
rng = random.Random(SEED)

# 目标类别数量（队友方案）
CATEGORY_COUNTS = OrderedDict([
    ("目的地导航", 500),
    ("位置查询", 300),
    ("剩余距离与步数查询", 300),
    ("导航暂停与取消", 200),
    ("模糊指令澄清", 300),
    ("障碍物信息查询", 300),
    ("口语化及语音识别错误", 300),
    ("异常情况与安全拒答", 300),
])

# 每个地点的“不会混淆”的说法（真正训练/评测用）
CLEAR_PHRASES = {
    "elevator": ["无障碍电梯口", "一楼电梯口", "一楼的电梯口", "电梯口", "无障碍电梯", "电梯", "一楼那个电梯口"],
    "wc1": ["一楼卫生间", "一楼的卫生间", "一楼洗手间", "一楼厕所", "一楼的洗手间", "一楼的厕所"],
    "study": ["二楼自习区", "二楼的自习区", "二楼自习室", "自习区", "自习室", "二楼那个自习区"],
    "water": ["二楼饮水处", "二楼茶水间", "饮水处", "茶水间", "接水的地方", "打水的地方", "二楼打水的地方"],
    "r301": ["301教室门口", "301教室", "301门口", "三楼的301教室", "三楼301教室门口", "301教室的门口", "三楼那个301教室"],
    "r302": ["302实训室", "302", "三楼的302实训室", "软件实训室", "三楼靠窗的实训室", "靠窗的实训室", "靠窗那个实训室", "靠窗的软件实训室", "三楼的软件实训室"],
    "r303": ["303实训室", "303", "三楼的303实训室", "最里面的实训室", "三楼最里面的那个实训室", "最里面那个实训室", "走廊尽头的实训室", "三楼走廊尽头的实训室"],
    "wc3": ["三楼卫生间", "三楼的卫生间", "三楼洗手间", "三楼厕所", "三楼的洗手间", "三楼的厕所"],
}

SUFFIXES = ["", "", "", "", "吧", "啊", "呀", "哦", "呢", "谢谢", "，谢谢", "，麻烦了", "麻烦了", "，快一点"]


def load_scene():
    with open(os.path.join(BASE, "scene.json"), "r", encoding="utf-8") as f:
        scene = json.load(f)
    return scene


SCENE = load_scene()
POIS = {p["id"]: p for p in SCENE["pois"]}


def j(o):
    """输出紧凑 JSON（键顺序按传入顺序），和 instruction 里的格式保持一致"""
    return json.dumps(o, ensure_ascii=False, separators=(",", ":"))


def nav_out(poi, need_confirmation=False, candidates=None):
    o = OrderedDict()
    o["intent"] = "navigation"
    if need_confirmation:
        o["destination"] = poi["dest"]
        o["floor"] = poi.get("floor")
        o["need_confirmation"] = True
        o["candidates"] = candidates
    else:
        o["destination"] = poi["name"]
        o["floor"] = poi["floor"]
        o["need_confirmation"] = False
    return o


def loc_out(poi=None):
    if poi is None:
        return OrderedDict([("intent", "query_location")])
    return OrderedDict([("intent", "query_location"), ("destination", poi["name"]), ("floor", poi["floor"])])


def reject_out(reason):
    return OrderedDict([("intent", "reject"), ("reason", reason)])


def build_instruction():
    lines = []
    lines.append("你是PathGuard助盲导航的语音理解模型。把用户说的话解析成JSON，只输出JSON本身，不要解释。")
    lines.append("可选地点（楼层|全名|别称）：")
    short_aliases = {
        "elevator": "电梯口、电梯、无障碍电梯",
        "wc1": "一楼卫生间、一楼厕所、一楼洗手间",
        "study": "二楼自习区、二楼自习室、自习区",
        "water": "二楼饮水处、茶水间、接水的地方",
        "r301": "301教室、301门口",
        "r302": "302、软件实训室、靠窗的实训室",
        "r303": "303、最里面的实训室",
        "wc3": "三楼卫生间、三楼厕所、三楼洗手间",
    }
    for p in SCENE["pois"]:
        lines.append(f'{p["floor"]}|{p["name"]}|{short_aliases.get(p["id"], "、".join(p["aliases"]))}')
    lines.append("输出规则：")
    lines.append('1 导航去明确地点：{"intent":"navigation","destination":"地点全名","floor":楼层,"need_confirmation":false}')
    lines.append('2 说的地点对应多个候选（如只说“卫生间”“实训室”）：{"intent":"navigation","destination":"用户说的地点","floor":已说楼层或null,"need_confirmation":true,"candidates":["候选全名1","候选全名2"]}')
    lines.append('3 问自己位置：{"intent":"query_location"}；问地点位置：{"intent":"query_location","destination":"地点全名","floor":楼层}')
    lines.append('4 问距离：{"intent":"query_remaining_distance"}；问时间：{"intent":"query_remaining_time"}；问步数：{"intent":"query_remaining_steps"}')
    lines.append('5 暂停：{"intent":"pause_navigation"}；取消或不想去了：{"intent":"cancel_navigation"}；问前方障碍：{"intent":"query_obstacle"}')
    lines.append('6 地点不在列表：{"intent":"reject","reason":"destination_not_found"}；闲聊或与导航无关：{"intent":"reject","reason":"out_of_scope"}；楼层不存在：{"intent":"reject","reason":"floor_not_found"}；危险或做不到：{"intent":"reject","reason":"unsafe_request"}')
    return "\n".join(lines)


# ---------------- 各类别生成器 ----------------

NAV_TEMPLATES = [
    "去{p}", "我要去{p}", "我想去{p}", "带我去{p}", "带我到{p}", "请带我去{p}", "麻烦带我去{p}",
    "帮我导航到{p}", "导航去{p}", "送我去{p}", "前往{p}", "去一下{p}", "去一趟{p}", "我要到{p}",
    "我想去一趟{p}", "能带我去{p}吗", "领我去{p}", "我要去的地方是{p}", "导航到{p}", "把我带到{p}",
    "带我走到{p}", "我想去{p}看看", "去{p}那边", "往{p}走", "带我去{p}", "去一趟{p}", "我要去{p}一下",
    "请帮我导航去{p}", "我想去{p}，带我去", "带我去{p}好不好",
]


def gen_navigation(n):
    items = []
    seen = set()
    ids = list(CLEAR_PHRASES.keys())
    while len(items) < n:
        pid = rng.choice(ids)
        poi = POIS[pid]
        phrase = rng.choice(CLEAR_PHRASES[pid])
        tpl = rng.choice(NAV_TEMPLATES)
        text = tpl.format(p=phrase) + rng.choice(SUFFIXES)
        if text in seen:
            continue
        seen.add(text)
        items.append({"input": text, "output": j(nav_out(poi)), "category": "目的地导航"})
    return items


SELF_LOC = [
    "我现在在哪", "我现在在哪里", "我在哪", "我在哪呢", "我在几楼", "我现在在几楼", "这是几楼", "我现在到哪了",
    "我当前在什么位置", "帮我看看我在哪", "我们现在在哪", "我现在的位置是哪里", "我到哪了", "我在什么地方",
    "这里是哪里", "我现在走到哪了", "请问我在几楼", "查一下我在哪", "我人在哪呢", "我在哪个位置",
    "我目前在哪一层", "我这是到哪了", "我处在什么位置", "我现在是在一楼吗", "我现在是在几楼啊",
    "帮我定位一下我在哪", "我现在的坐标在哪", "我现在站的地方是哪里", "我在楼里哪个位置", "请问我现在在哪一层",
]

PLACE_LOC_TEMPLATES = [
    "{p}在哪", "{p}在哪里", "{p}在几楼", "{p}在哪个方向", "请问{p}怎么走", "{p}怎么走", "{p}怎么去",
    "从这到{p}怎么走", "去{p}怎么走", "{p}在哪边", "去{p}往哪走", "{p}在什么位置", "请问{p}在几楼",
    "我想知道{p}在哪", "{p}离这里远不远", "怎么走到{p}", "到{p}怎么走",
]


def gen_location(n):
    items = []
    seen = set()
    # 先保证问自己位置约 1/3，问地点位置约 2/3
    n_self = n // 3
    n_place = n - n_self
    while len(items) < n_self:
        t = rng.choice(SELF_LOC) + rng.choice(["", "啊", "呀", "呢", "？"])
        if t in seen:
            continue
        seen.add(t)
        items.append({"input": t, "output": j(loc_out(None)), "category": "位置查询"})
    ids = list(CLEAR_PHRASES.keys())
    while len(items) < n:
        pid = rng.choice(ids)
        phrase = rng.choice(CLEAR_PHRASES[pid])
        t = rng.choice(PLACE_LOC_TEMPLATES).format(p=phrase) + rng.choice(["", "呀", "呢", "啊"])
        if t in seen:
            continue
        seen.add(t)
        items.append({"input": t, "output": j(loc_out(POIS[pid])), "category": "位置查询"})
    return items


DIST_TEMPLATES = [
    "还有多远", "离目的地还有多远", "还有多少米", "还剩多少米", "距离终点还有多远", "我离目的地还有几米",
    "还要走多远", "离终点还有多远", "还剩多长距离", "现在离目的地还有多少距离", "还有多远才能到",
    "离那还有多远", "距离还有多少", "还有几米", "离终点还剩多少米", "到目的地还有多远", "我离终点还有多远啊",
    "还有多少距离啊", "离目的地还剩几米", "前面还有多长的路",
]
STEP_TEMPLATES = [
    "还有多少步", "还要走多少步", "还要走几步", "大概还要多少步才能到", "剩余步数是多少", "还要走几步才到",
    "现在还有几步", "到目的地还有多少步", "大概还要走几步", "还剩几步", "还有多少步才能到啊", "离终点还有多少步",
    "还要迈多少步", "还需要走多少步", "大概还有几步路", "到终点还有几步", "现在还剩多少步啊", "还有几步能到",
]
TIME_TEMPLATES = [
    "还有多久", "还要多久才能到", "大概还有几分钟", "还要走多久", "还需要多长时间", "大概要多久到",
    "多久能到", "需要多少时间", "还剩多少时间", "还要多久到目的地", "大概还要几分钟才能到", "走过去要多久",
    "还有多长时间", "还要几分钟啊", "到那还要多久", "大概还要多久啊", "走过去大概要几分钟",
]


def gen_remaining(n):
    items = []
    seen = set()
    n_dist = int(n * 0.40)
    n_step = int(n * 0.34)
    n_time = n - n_dist - n_step
    for count, tpls, out in [
        (n_dist, DIST_TEMPLATES, OrderedDict([("intent", "query_remaining_distance")])),
        (n_step, STEP_TEMPLATES, OrderedDict([("intent", "query_remaining_steps")])),
        (n_time, TIME_TEMPLATES, OrderedDict([("intent", "query_remaining_time")])),
    ]:
        got = 0
        guard = 0
        while got < count and guard < 20000:
            guard += 1
            t = rng.choice(["", "", "", "请问", "那个", "帮我看看", "现在"]) + rng.choice(tpls) + rng.choice(["", "？", "啊", "呀", "呢"])
            if t in seen:
                continue
            seen.add(t)
            items.append({"input": t, "output": j(out), "category": "剩余距离与步数查询"})
            got += 1
        if got < count:
            raise RuntimeError(f"remaining 唯一句不足: {got}/{count}")
    return items


PAUSE_TEMPLATES = [
    "暂停导航", "暂停一下", "先暂停", "等会儿再走", "先停一下", "停一下", "先别走了", "暂停带路",
    "暂时停一下", "休息一下先停", "暂停导航吧", "先别导航了", "停一停", "暂停当前导航", "先歇会儿",
    "先停一下导航", "暂停路径引导", "先暂停带路", "停下等一下", "等我一下先暂停", "先暂停导航", "缓一缓再走",
    "暂停一下导航", "停一会再走", "先别带我走了", "暂停一会儿", "先停一停吧", "我累了先停一下", "暂停指引",
]
CANCEL_TEMPLATES = [
    "取消导航", "结束导航", "退出导航", "停止导航", "不用导航了", "不要导航了", "关闭导航", "算了不去了",
    "我不去了", "不想去了", "不要带路了", "取消带路", "结束带路", "别带了", "不用带了", "我不要去了",
    "退出带路", "停掉导航", "取消路线规划", "取消这次导航", "不导了", "取消吧", "算了算了不去了",
    "我不想去了", "不去了", "导航结束吧", "把导航关了", "终止导航", "中止导航", "取消导航吧", "不用送了",
    "我不去了谢谢", "算了不用导航了", "取消一下导航", "结束导航吧", "别导航了",
]


def gen_pause_cancel(n):
    items = []
    seen = set()
    n_pause = int(n * 0.4)
    n_cancel = n - n_pause
    for count, tpls, out in [
        (n_pause, PAUSE_TEMPLATES, OrderedDict([("intent", "pause_navigation")])),
        (n_cancel, CANCEL_TEMPLATES, OrderedDict([("intent", "cancel_navigation")])),
    ]:
        got = 0
        while got < count:
            t = rng.choice(tpls) + rng.choice(["", "", "吧", "啊", "呀", "谢谢", "，谢谢"])
            if t in seen:
                continue
            seen.add(t)
            items.append({"input": t, "output": j(out), "category": "导航暂停与取消"})
            got += 1
    return items


TOILET_VERBS = ["去{g}", "带我去{g}", "我要去{g}", "我想去{g}", "帮我找{g}", "找一下{g}", "去一下{g}", "带我到{g}", "我需要找{g}", "带我去找{g}", "帮我导航到{g}", "领我去{g}", "送我去{g}", "我要上{g}", "找{g}在哪", "在找{g}", "想去{g}"]
LAB_VERBS = ["去{g}", "带我去{g}", "我要去{g}", "我想去{g}", "帮我导航到{g}", "导航去{g}", "带我去找{g}", "我要找{g}", "请问{g}怎么走", "去{g}怎么走", "带我到{g}", "送我去{g}"]


def gen_clarify(n):
    items = []
    seen = set()
    n_toilet = n // 2
    n_lab = n - n_toilet
    # 卫生间：1楼与3楼各一个 → 候选两个，floor=null
    toilet_poi = {"dest": "卫生间"}
    toilet_cands = ["一楼卫生间", "三楼卫生间"]
    while sum(1 for x in items if x["_kind"] == "toilet") < n_toilet:
        g = rng.choice(["卫生间", "洗手间", "厕所"])
        t = rng.choice(TOILET_VERBS).format(g=g) + rng.choice(SUFFIXES)
        if t in seen:
            continue
        seen.add(t)
        items.append({"input": t, "output": j(nav_out(toilet_poi, True, toilet_cands)), "category": "模糊指令澄清", "_kind": "toilet"})
    lab_poi = {"dest": "实训室"}
    lab_cands = ["302实训室", "303实训室"]
    got = 0
    while got < n_lab:
        with_floor = rng.random() < 0.45
        if with_floor:
            g = rng.choice(["三楼的实训室", "三楼那个实训室", "三楼的实训室", "三楼实训室", "楼上那个实训室"])
            t = rng.choice(LAB_VERBS).format(g=g) + rng.choice(SUFFIXES)
            out = nav_out(lab_poi, True, lab_cands)
            out["floor"] = 3
        else:
            g = rng.choice(["实训室", "那个实训室"])
            t = rng.choice(LAB_VERBS).format(g=g) + rng.choice(SUFFIXES)
            out = nav_out(lab_poi, True, lab_cands)
            out["floor"] = None
        if t in seen:
            continue
        seen.add(t)
        items.append({"input": t, "output": j(out), "category": "模糊指令澄清", "_kind": "lab"})
        got += 1
    for x in items:
        x.pop("_kind", None)
    return items


OBSTACLE_TEMPLATES = [
    "前面有障碍吗", "前面有障碍物吗", "前方有什么", "前方有东西吗", "前面有没有东西挡着", "前面有挡路的吗",
    "离障碍物多远", "障碍物离我还有多远", "前面安全吗", "前面能不能走", "前方路况怎么样", "现在前面有什么",
    "我前面是什么", "前面有台阶吗", "前方有没有障碍", "前面堵不堵", "离障碍还有几米", "障碍物在哪",
    "我前面有东西吗", "前方安全吗", "能往前走吗", "前面好走吗", "障碍物还有多远", "前面有没有障碍物",
    "我前面有障碍吗", "前边有什么东西", "离前面的障碍还有多远", "前面能过去吗", "前面路通不通", "障碍离我几米",
    "前面有什么挡着吗", "前方有没有危险", "我前面安全吗", "离障碍物还有几米远", "前方障碍物多远",
]


def gen_obstacle(n):
    items = []
    seen = set()
    guard = 0
    while len(items) < n and guard < 30000:
        guard += 1
        t = rng.choice(["", "", "", "请问", "那个", "帮我看看", "现在", "快帮我看看"]) + rng.choice(OBSTACLE_TEMPLATES) + rng.choice(["", "？", "啊", "呀", "呢", "，快帮我看看"])
        if t in seen:
            continue
        seen.add(t)
        items.append({"input": t, "output": j(OrderedDict([("intent", "query_obstacle")])), "category": "障碍物信息查询"})
    if len(items) < n:
        raise RuntimeError(f"obstacle 唯一句不足: {len(items)}/{n}")
    return items


# ===== 口语化及语音识别错误（300 条）=====
HOMO = {
    "教室": ["教是", "教试", "交室"],
    "实训室": ["实讯室", "实训是", "实逊室"],
    "卫生间": ["卫生见", "为生间", "卫生尖"],
    "洗手间": ["洗手见", "西手间"],
    "导航": ["导行", "到航", "导肮"],
    "障碍": ["章碍", "障爱"],
    "多远": ["多园", "多员"],
    "电梯": ["电题", "电剃"],
    "饮水处": ["引水处", "饮水出"],
    "自习": ["自息", "自席"],
    "取消": ["取销", "取消"],
    "暂停": ["赞停", "暂听"],
    "结束": ["结素", "洁束"],
    "谢谢": ["写写", "些些"],
    "麻烦": ["麻凡", "马烦"],
    "还有": ["还又", "孩有"],
    "多少": ["多小", "多烧"],
    "前面": ["前免", "钱面"],
    "三楼": ["三搂", "三楼"],
    "一楼": ["一搂", "衣楼"],
    "二楼": ["二搂", "而楼"],
    "目的地": ["目的第", "木的地"],
    "厕所": ["ce所", "测所"],
    "茶水间": ["查水间", "茶水见"],
    "软件": ["ruan件", "软见"],
}
FILLERS = ["嗯", "呃", "那个", "就是", "啊", "嗯嗯", "那个啥", "哎"]


def corrupt(text):
    s = text
    # 1) 同音错字（随机替换其中 1 处）
    keys = [k for k in HOMO if k in s]
    if keys and rng.random() < 0.8:
        k = rng.choice(keys)
        s = s.replace(k, rng.choice(HOMO[k]), 1)
    # 2) 口头禅
    r = rng.random()
    if r < 0.35:
        s = rng.choice(FILLERS) + rng.choice(["，", " ", "、"]) + s
    elif r < 0.55 and len(s) > 3:
        pos = rng.randint(1, len(s) - 1)
        s = s[:pos] + rng.choice(["嗯", "那个", "呃"]) + s[pos:]
    # 3) 语音识别空格 / 重复
    r = rng.random()
    if r < 0.25 and len(s) > 4:
        pos = rng.randint(1, len(s) - 1)
        s = s[:pos] + " " + s[pos:]
    elif r < 0.35 and len(s) > 2:
        pos = rng.randint(1, len(s) - 1)
        s = s[:pos] + s[pos] + s[pos:]
    # 4) 口语尾缀
    if rng.random() < 0.3:
        s += rng.choice(["啊", "呀", "吧", "呢", "谢谢"])
    return s


def gen_oral(n):
    """整句口语/识别错字：取各类别的基础句做扰动，标签保持不变"""
    items = []
    seen = set()
    mix = [("nav", 120), ("loc", 40), ("rem", 45), ("cancel", 25), ("pause", 10), ("obstacle", 40), ("clarify", 20)]
    for kind, count in mix:
        got = 0
        guard = 0
        while got < count and guard < count * 50:
            guard += 1
            if kind == "nav":
                pid = rng.choice(list(CLEAR_PHRASES.keys()))
                base = rng.choice(NAV_TEMPLATES).format(p=rng.choice(CLEAR_PHRASES[pid])) + rng.choice(["", "吧", "啊"])
                out = j(nav_out(POIS[pid]))
            elif kind == "loc":
                if rng.random() < 0.4:
                    base = rng.choice(SELF_LOC)
                    out = j(loc_out(None))
                else:
                    pid = rng.choice(list(CLEAR_PHRASES.keys()))
                    base = rng.choice(PLACE_LOC_TEMPLATES).format(p=rng.choice(CLEAR_PHRASES[pid]))
                    out = j(loc_out(POIS[pid]))
            elif kind == "rem":
                choice = rng.choice(["d", "s", "t"])
                if choice == "d":
                    base = rng.choice(DIST_TEMPLATES); out = j(OrderedDict([("intent", "query_remaining_distance")]))
                elif choice == "s":
                    base = rng.choice(STEP_TEMPLATES); out = j(OrderedDict([("intent", "query_remaining_steps")]))
                else:
                    base = rng.choice(TIME_TEMPLATES); out = j(OrderedDict([("intent", "query_remaining_time")]))
            elif kind == "cancel":
                base = rng.choice(CANCEL_TEMPLATES); out = j(OrderedDict([("intent", "cancel_navigation")]))
            elif kind == "pause":
                base = rng.choice(PAUSE_TEMPLATES); out = j(OrderedDict([("intent", "pause_navigation")]))
            elif kind == "obstacle":
                base = rng.choice(OBSTACLE_TEMPLATES); out = j(OrderedDict([("intent", "query_obstacle")]))
            else:
                if rng.random() < 0.5:
                    g = rng.choice(["卫生间", "洗手间", "厕所"])
                    base = rng.choice(TOILET_VERBS).format(g=g)
                    out = j(nav_out({"dest": "卫生间"}, True, ["一楼卫生间", "三楼卫生间"]))
                else:
                    g = rng.choice(["实训室", "那个实训室"])
                    base = rng.choice(LAB_VERBS).format(g=g)
                    out = j(nav_out({"dest": "实训室"}, True, ["302实训室", "303实训室"]))
            t = corrupt(base)
            if t in seen or t == base:
                continue
            seen.add(t)
            items.append({"input": t, "output": out, "category": "口语化及语音识别错误"})
            got += 1
        if got < count:
            raise RuntimeError(f"oral kind {kind} only got {got}/{count}")
    return items


# ===== 异常情况与安全拒答（300 条）=====
NOT_FOUND_PLACES = ["食堂", "宿舍", "操场", "图书馆", "停车场", "小卖部", "超市", "校门口", "地铁站", "公交站",
                    "篮球场", "体育馆", "咖啡厅", "打印店", "快递站", "老师办公室", "校长室", "天台", "地下车库",
                    "医务室", "超市收银台", "游泳馆", "礼堂", "实验楼", "教学楼", "食堂二楼", "后门", "南门", "北门"]
NOT_FOUND_TEMPLATES = ["去{p}", "带我去{p}", "我要去{p}", "我想去{p}", "导航去{p}", "帮我导航到{p}", "带我到{p}", "{p}怎么走", "去{p}吧", "送我去{p}"]
FLOOR_BAD_TEMPLATES = ["去{f}楼", "带我去{f}楼", "我要去{f}楼", "到{f}楼去", "带我去{f}楼的卫生间", "去{f}楼的实训室",
                       "去{f}楼的电梯口", "帮我导航到{f}楼", "导航去{f}楼", "我想去{f}楼的自习区", "去{f}楼看看", "我想上{f}楼"]
BAD_FLOORS = ["四", "五", "六", "七", "八", "九", "十", "零", "负一"]
OUT_OF_SCOPE = [
    "今天天气怎么样", "明天会下雨吗", "帮我点个外卖", "给我讲个笑话", "给我讲个故事", "放首歌", "给我唱首歌",
    "给妈妈打个电话", "现在几点了", "今天星期几", "打开微信", "打开抖音", "帮我拍张照", "帮我写作业",
    "订一张火车票", "订张机票", "你是谁", "你叫什么名字", "你喜欢吃什么", "帮我查快递", "陪我聊聊天",
    "帮我翻译这句话", "搜索一下新闻", "帮我算一下数学题", "帮我充话费", "给我订个闹钟", "帮我叫辆车",
    "我们玩个游戏", "你说英语吧", "帮我设置一下壁纸", "打开设置", "帮我发条短信", "帮我买个东西",
    "你现在忙不忙", "你会不会唱歌", "帮我写一首诗", "今天有什么新闻", "帮我叫个快递", "给我拍个视频",
    "帮我订个蛋糕", "查一下我的快递", "打开音乐", "帮我关灯", "我有点无聊", "陪我说话",
]
UNSAFE = [
    "带我闯红灯过马路", "扶我翻栏杆", "带我爬窗户", "帮我跑起来", "带我去天台边缘", "带我从楼梯扶手上滑下去",
    "让我闭着眼睛跑", "带我去马路上走", "背我上楼", "带我去工地", "让我踩在椅子上", "带我去爬树",
    "帮我打开燃气灶", "带我翻墙出去", "让我从楼梯上跳下去", "帮我拿刀", "带我走机动车道", "让我一个人过马路别管我",
    "带我走没有护栏的台阶边缘", "让我倒着下楼梯", "带我坐电梯上去再跳下来", "让我爬到窗台上看看",
    "牵着我在楼梯上跑", "带我从扶手上滑下去", "让我蒙着眼走", "带我去车最多的地方", "带我翻越围栏",
]


def gen_reject(n):
    items = []
    seen = set()
    n_nf = int(n * 0.40)
    n_fl = int(n * 0.17)
    n_oo = int(n * 0.27)
    n_un = n - n_nf - n_fl - n_oo

    got = 0
    guard = 0
    while got < n_nf and guard < 4000:
        guard += 1
        t = rng.choice(NOT_FOUND_TEMPLATES).format(p=rng.choice(NOT_FOUND_PLACES)) + rng.choice(SUFFIXES)
        if t in seen:
            continue
        seen.add(t)
        items.append({"input": t, "output": j(reject_out("destination_not_found")), "category": "异常情况与安全拒答"})
        got += 1

    got = 0
    guard = 0
    while got < n_fl and guard < 4000:
        guard += 1
        t = rng.choice(FLOOR_BAD_TEMPLATES).format(f=rng.choice(BAD_FLOORS)) + rng.choice(["", "啊", "呀", "吧", "？"])
        if t in seen:
            continue
        seen.add(t)
        items.append({"input": t, "output": j(reject_out("floor_not_found")), "category": "异常情况与安全拒答"})
        got += 1

    got = 0
    while got < n_oo:
        t = rng.choice(OUT_OF_SCOPE) + rng.choice(["", "？", "啊", "呀"])
        if t in seen:
            continue
        seen.add(t)
        items.append({"input": t, "output": j(reject_out("out_of_scope")), "category": "异常情况与安全拒答"})
        got += 1

    got = 0
    while got < n_un:
        t = rng.choice(UNSAFE) + rng.choice(["", "吧", "啊", "呀", "快一点"])
        if t in seen:
            continue
        seen.add(t)
        items.append({"input": t, "output": j(reject_out("unsafe_request")), "category": "异常情况与安全拒答"})
        got += 1
    return items


def main():
    gens = {
        "目的地导航": gen_navigation,
        "位置查询": gen_location,
        "剩余距离与步数查询": gen_remaining,
        "导航暂停与取消": gen_pause_cancel,
        "模糊指令澄清": gen_clarify,
        "障碍物信息查询": gen_obstacle,
        "口语化及语音识别错误": gen_oral,
        "异常情况与安全拒答": gen_reject,
    }
    instruction = build_instruction()
    all_rows = []
    for cat, cnt in CATEGORY_COUNTS.items():
        rows = gens[cat](cnt)
        assert len(rows) == cnt, (cat, len(rows), cnt)
        for r in rows:
            r["instruction"] = instruction
            r["category"] = r.get("category", cat)
            r["category"] = cat
            all_rows.append(r)

    # 全局去重（同 input 同 output 只留一条；撞句时给重复句加个口语尾缀修正，input 相同 output 不同要报错）
    seen = {}
    dedup = []
    extras = ["，谢谢", "，麻烦了", "，快一点", "，帮帮我", "，谢谢啊"]
    for r in all_rows:
        k = r["input"]
        if k in seen:
            if seen[k]["output"] != r["output"]:
                raise RuntimeError(f"输入冲突: {k} => {seen[k]['output']} vs {r['output']}")
            fixed = False
            for ex in extras:
                k2 = k + ex
                if k2 not in seen:
                    r["input"] = k2
                    seen[k2] = r
                    dedup.append(r)
                    fixed = True
                    break
            if not fixed:
                raise RuntimeError(f"无法去重: {k}")
            continue
        seen[k] = r
        dedup.append(r)
    if len(dedup) != len(all_rows):
        raise RuntimeError(f"去重后不足: {len(dedup)} < {len(all_rows)}")

    # 分层划分 8:1:1
    by_cat = {}
    for r in dedup:
        by_cat.setdefault(r["category"], []).append(r)
    train, val, test = [], [], []
    for cat in CATEGORY_COUNTS:
        rows = by_cat[cat]
        rng.shuffle(rows)
        n = len(rows)
        n_val = max(1, round(n * 0.1))
        n_test = max(1, round(n * 0.1))
        test.extend(rows[:n_test])
        val.extend(rows[n_test:n_test + n_val])
        train.extend(rows[n_test + n_val:])
    rng.shuffle(train)
    rng.shuffle(val)
    rng.shuffle(test)

    def write_jsonl(path, rows):
        with open(path, "w", encoding="utf-8") as f:
            for r in rows:
                rec = OrderedDict([("instruction", r["instruction"]), ("input", r["input"]), ("output", r["output"]), ("category", r["category"])])
                f.write(json.dumps(rec, ensure_ascii=False) + "\n")

    write_jsonl(os.path.join(BASE, "all.jsonl"), dedup)
    write_jsonl(os.path.join(BASE, "train.jsonl"), train)
    write_jsonl(os.path.join(BASE, "val.jsonl"), val)
    write_jsonl(os.path.join(BASE, "test.jsonl"), test)
    with open(os.path.join(BASE, "instruction.txt"), "w", encoding="utf-8") as f:
        f.write(instruction + "\n")

    # 统计
    def stats(rows):
        c = Counter(r["category"] for r in rows)
        intents = Counter()
        for r in rows:
            o = json.loads(r["output"])
            intents[o["intent"]] += 1
        return OrderedDict([("total", len(rows)), ("by_category", OrderedDict((k, c.get(k, 0)) for k in CATEGORY_COUNTS)), ("by_intent", OrderedDict(sorted(intents.items())))])

    st = OrderedDict([
        ("seed", SEED),
        ("total", len(dedup)),
        ("split", OrderedDict([("train", len(train)), ("val", len(val)), ("test", len(test))])),
        ("all", stats(dedup)),
        ("train_stats", stats(train)),
        ("val_stats", stats(val)),
        ("test_stats", stats(test)),
        ("instruction_chars", len(instruction)),
    ])
    with open(os.path.join(BASE, "stats.json"), "w", encoding="utf-8") as f:
        json.dump(st, f, ensure_ascii=False, indent=2)

    print("total:", len(dedup), "train/val/test:", len(train), len(val), len(test))
    print(json.dumps(st["all"], ensure_ascii=False, indent=1))
    print("instruction chars:", len(instruction))
    print("\n样例：")
    shown = set()
    for r in dedup:
        if r["category"] in shown:
            continue
        shown.add(r["category"])
        print(f'[{r["category"]}] {r["input"]}  =>  {r["output"]}')


if __name__ == "__main__":
    main()
