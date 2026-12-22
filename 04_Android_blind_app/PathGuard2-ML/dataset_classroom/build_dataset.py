# -*- coding: utf-8 -*-
"""
PathGuard2 教室场景 + 动态地点列表 数据集生成器。
输出（dataset_classroom/）：
  instruction_template.txt   含 {{POIS}} 占位符的系统提示词（安卓 App 也使用同一模板）
  all_classroom.jsonl        2500 条教室场景数据（8 类，与队友方案一致）
  train.jsonl                2000 教室 + 500 动态场景（实训中心/图书馆）
  val.jsonl                  250 教室
  test.jsonl                 250 教室（独立测试）
  dynamic_test.jsonl         150 条未见场景（展览厅）动态地点泛化测试
  stats.json / samples.json
说明：动态场景样本用来教模型“从当前提示词的 POI 列表里找/复制地点名”，
      不是死记固定 8 个地点；App 运行时会用队友 scene_meta 的实时 POI 名称替换 {{POIS}}。
"""
import json
import os
import random
from collections import Counter, OrderedDict

HERE = os.path.dirname(os.path.abspath(__file__))
SEED = 42

TEMPLATE = """你是PathGuard本地语义理解模型。只输出JSON本身，不要解释，不要输出代码块。
当前场地可选地点（全名）：
{{POIS}}
输出规则：
1 导航去明确地点：{"intent":"navigation","destination":"地点全名","need_confirmation":false}
2 说法模糊或对应多个地点：{"intent":"navigation","destination":"用户原词","need_confirmation":true,"candidates":["候选全名1","候选全名2"]}
3 问自己在哪：{"intent":"query_location"}；问某地点在哪：{"intent":"query_location","destination":"地点全名"}；问还有多远：{"intent":"query_remaining_distance"}；问还有多少步：{"intent":"query_remaining_steps"}；问还要多久：{"intent":"query_remaining_time"}；问前方有没有障碍：{"intent":"query_obstacle"}
4 暂停导航：{"intent":"pause_navigation"}；取消或不想去了：{"intent":"cancel_navigation"}
5 地点不在列表：{"intent":"reject","reason":"destination_not_found"}；闲聊或与导航无关：{"intent":"reject","reason":"out_of_scope"}；说的楼层不存在：{"intent":"reject","reason":"floor_not_found"}；危险或做不到：{"intent":"reject","reason":"unsafe_request"}"""

CLASSROOM = {
    "venue": "教室",
    "pois": [
        {"name": "教室前门", "aliases": ["教室前门", "前门", "教室入口", "大门"], "generic": "门口"},
        {"name": "讲台", "aliases": ["讲台", "讲台前", "黑板前面", "讲台旁边"], "generic": "前面"},
        {"name": "第一排座位区", "aliases": ["第一排座位区", "第一排", "第一排座位", "最前排", "前排座位"], "generic": "座位"},
        {"name": "中间过道", "aliases": ["中间过道", "过道", "走道", "中间走廊"]},
        {"name": "靠窗座位区", "aliases": ["靠窗座位区", "靠窗", "窗边", "靠窗座位", "窗边座位", "窗户边"], "generic": "座位"},
        {"name": "靠门座位区", "aliases": ["靠门座位区", "靠门", "门边座位", "靠门那排", "门旁座位"], "generic": "座位"},
        {"name": "后排座位区", "aliases": ["后排座位区", "后排", "最后排", "最后一排", "后排座位", "最后面"], "generic": "座位"},
        {"name": "教室后门", "aliases": ["教室后门", "后门", "后门口", "教室出口"], "generic": "门口"},
    ],
}

SCENE_B = {
    "venue": "实训中心",
    "pois": [
        {"name": "实训中心前门", "aliases": ["实训中心前门", "前门", "中心大门"], "generic": "门口"},
        {"name": "接待台", "aliases": ["接待台", "前台", "服务台"]},
        {"name": "第一实训室", "aliases": ["第一实训室", "一室", "第一个实训室"], "generic": "实训室"},
        {"name": "第二实训室", "aliases": ["第二实训室", "二室", "第二个实训室"], "generic": "实训室"},
        {"name": "器材室", "aliases": ["器材室", "器材间", "工具间"]},
        {"name": "靠窗训练区", "aliases": ["靠窗训练区", "靠窗", "窗边训练区"], "generic": "训练区"},
        {"name": "后排训练区", "aliases": ["后排训练区", "后排", "最后面"], "generic": "训练区"},
        {"name": "实训中心后门", "aliases": ["实训中心后门", "后门"], "generic": "门口"},
    ],
}

SCENE_C = {
    "venue": "图书馆",
    "pois": [
        {"name": "图书馆入口", "aliases": ["图书馆入口", "入口", "大门"], "generic": "门口"},
        {"name": "借阅台", "aliases": ["借阅台", "借书处", "服务台"]},
        {"name": "自习区", "aliases": ["自习区", "自习室", "自习座位"]},
        {"name": "电子阅览区", "aliases": ["电子阅览区", "电子阅览室", "电脑区"]},
        {"name": "期刊区", "aliases": ["期刊区", "杂志区", "报纸区"]},
        {"name": "靠窗阅读区", "aliases": ["靠窗阅读区", "靠窗", "窗边座位"], "generic": "阅读区"},
        {"name": "后排书库", "aliases": ["后排书库", "书库", "最后面"], "generic": "阅读区"},
        {"name": "图书馆出口", "aliases": ["图书馆出口", "出口", "后门"], "generic": "门口"},
    ],
}

# 完全未参与训练的场景（动态泛化测试）
SCENE_D = {
    "venue": "展览厅",
    "pois": [
        {"name": "展厅入口", "aliases": ["展厅入口", "入口", "大门"], "generic": "门口"},
        {"name": "服务台", "aliases": ["服务台", "前台", "咨询处"]},
        {"name": "一号展区", "aliases": ["一号展区", "第一展区", "一区"], "generic": "展区"},
        {"name": "二号展区", "aliases": ["二号展区", "第二展区", "二区"], "generic": "展区"},
        {"name": "休息区", "aliases": ["休息区", "休息的地方", "座位区"]},
        {"name": "靠窗展台", "aliases": ["靠窗展台", "靠窗", "窗边展台"], "generic": "展台"},
        {"name": "后排展台", "aliases": ["后排展台", "后排", "最后面"], "generic": "展台"},
        {"name": "展厅出口", "aliases": ["展厅出口", "出口", "后门"], "generic": "门口"},
    ],
}


def j(obj):
    return json.dumps(obj, ensure_ascii=False, separators=(",", ":"))


def instruction_for(scene):
    names = "、".join(p["name"] for p in scene["pois"])
    return TEMPLATE.replace("{{POIS}}", names)


def groups(scene):
    g = OrderedDict()
    for p in scene["pois"]:
        if p.get("generic"):
            g.setdefault(p["generic"], []).append(p["name"])
    return {k: v for k, v in g.items() if len(v) >= 2}


def gen_classroom_rows(scene, rng, n_by_cat, seen=None):
    """按 8 类生成数据（instruction 为该场景模板）"""
    seen = seen if seen is not None else {}
    out = []
    ins = instruction_for(scene)
    pois = scene["pois"]

    def add(inp, obj, cat):
        inp = " ".join(inp.split())
        key = inp
        val = j(obj)
        if key in seen:
            if seen[key] != val:
                return False
            return False
        seen[key] = val
        out.append(OrderedDict([("instruction", ins), ("input", inp), ("output", val), ("category", cat)]))
        return True

    def fill(cat, count, builder):
        got = 0
        tries = 0
        while got < count and tries < count * 60:
            tries += 1
            r = builder()
            if r is None:
                continue
            inp, obj = r
            if add(inp, obj, cat):
                got += 1
        if got < count:
            raise RuntimeError(f"生成不足: {cat} {got}/{count}")

    # 1 目的地导航 500
    nav_prefix = ["去", "带我去", "我想去", "我要去", "导航去", "导航到", "带我到", "请带我去", "麻烦带我去",
                  "领我去", "送我到", "前往", "我想走到", "帮我导航到", "走，去", "请帮我导航去"]
    nav_suffix = ["", "", "", "吧", "啊", "一下", "谢谢", "可以吗", "怎么走", "在哪"]

    def b_nav():
        p = rng.choice(pois)
        a = rng.choice(p["aliases"])
        return rng.choice(nav_prefix) + a + rng.choice(nav_suffix), OrderedDict([
            ("intent", "navigation"), ("destination", p["name"]), ("need_confirmation", False)])
    fill("目的地导航", n_by_cat["目的地导航"], b_nav)

    # 2 位置查询 300
    loc_tpl = ["我在哪", "我现在在哪", "我现在在哪里", "我现在在什么地方", "我这是到哪了",
               "{a}在哪", "{a}在哪里", "{a}怎么走", "请问{a}在哪里", "我想知道{a}在哪",
               "{a}在什么位置", "带我去{a}要怎么走", "去{a}怎么走"]

    def b_loc():
        if rng.random() < 0.45:
            q = rng.choice(["我在哪", "我现在在哪", "我现在在哪里", "我现在在什么地方", "我这是到哪了",
                            "我现在是在教室的哪里"])
            return q, OrderedDict([("intent", "query_location")])
        p = rng.choice(pois)
        a = rng.choice(p["aliases"])
        q = rng.choice(loc_tpl).format(a=a)
        return q, OrderedDict([("intent", "query_location"), ("destination", p["name"])])
    fill("位置查询", n_by_cat["位置查询"], b_loc)

    # 3 剩余距离/步数/时间 300
    dist_tpl = ["还有多远", "离目的地还有多远", "还有多远才能到", "还有多远的距离", "现在离终点还有多少米",
                "还要走多少米", "还有几米到", "离{a}还有多远"]
    step_tpl = ["还有多少步", "还有多少步才能到", "还有几步啊", "还要走多少步", "大概还有几步到",
                "离到那还有多少步", "还有多少步到{a}"]
    time_tpl = ["还要多久", "还有多久才能到", "大约还要多长时间", "还要走几分钟", "到那还要多久啊",
                "预计还要多长时间能到", "到{a}还要多久"]
    kinds = [("query_remaining_distance", dist_tpl), ("query_remaining_steps", step_tpl),
             ("query_remaining_time", time_tpl)]

    remain_pre = ["", "呃", "那个", "请问", "问一下", "现在", "大概", "我"]
    remain_suf = ["", "？", "啊", "呢", "呀", "吗", "谢谢"]

    def b_remain():
        intent, tpls = rng.choice(kinds)
        p = rng.choice(pois)
        t = rng.choice(tpls).format(a=rng.choice(p["aliases"]))
        t = rng.choice(remain_pre) + t + rng.choice(remain_suf)
        return t, OrderedDict([("intent", intent)])
    fill("剩余距离与步数查询", n_by_cat["剩余距离与步数查询"], b_remain)

    # 4 暂停与取消 200
    pause_tpl = ["暂停", "暂停导航", "先停一下", "停一下", "暂停一下导航", "先别走了", "停一停", "暂时停一下",
                 "等一下再走", "暂停带路"]
    cancel_tpl = ["取消导航", "取消", "算了", "算了不去了", "不去了", "不想去了", "结束导航", "退出导航",
                  "停止导航", "不用带了", "我不要去了", "取消目的地", "别导航了"]

    pc_pre = ["", "呃", "那个", "好吧", "嗯", "先", "请", "帮我", "麻烦"]
    pc_suf = ["", "吧", "啊", "一下", "谢谢", "好吗", "可以吗"]

    def b_pc():
        if rng.random() < 0.4:
            t = rng.choice(pause_tpl) + rng.choice(["", "吧", "一下", "啊", "好吗"])
            return t, OrderedDict([("intent", "pause_navigation")])
        t = rng.choice(cancel_tpl)
        t = rng.choice(pc_pre) + rng.choice(["", "，", " "]) + t + rng.choice(pc_suf)
        return t, OrderedDict([("intent", "cancel_navigation")])
    fill("导航暂停与取消", n_by_cat["导航暂停与取消"], b_pc)

    # 5 模糊指令澄清 300
    gg = groups(scene)

    generic_words = {
        "座位": ["座位", "座位区", "坐的地方", "坐位", "能坐的地方", "有座位的地方", "空座位", "坐的位置", "位子", "椅子"],
        "门口": ["门口", "门那边", "门旁边", "出入口", "门附近", "进出的门"],
        "前面": ["前面", "前边", "前头", "靠前的位置"],
        "讲台区": ["讲台", "讲台那边", "讲桌", "老师站的地方", "前面讲课的地方"],
        "实训室": ["实训室", "实训间", "练习室"],
        "训练区": ["训练区", "训练的地方", "练习区"],
        "操作台": ["操作台", "操作桌", "工作台", "做实验的地方"],
        "工位": ["工位", "座位", "机位", "电脑桌", "干活的位置"],
        "阅读区": ["阅读区", "看书的地方", "阅读的地方", "阅览区"],
        "阅览区": ["阅览区", "看书的地方", "阅览的地方"],
        "自习区": ["自习区", "自习的地方", "学习的地方", "自习座位"],
        "书架区": ["书架", "书架区", "书库", "放书的地方", "书柜"],
        "展区": ["展区", "展览区", "展示区"],
        "展台": ["展台", "展位", "展示台"],
        "楼梯": ["楼梯", "楼梯口", "楼梯间", "上楼的地方", "下楼的地方"],
        "电梯": ["电梯", "电梯口", "电梯间", "坐电梯的地方"],
        "卫生间": ["卫生间", "厕所", "洗手间", "方便的地方", "解手的地方"],
        "饮水": ["饮水机", "接水的地方", "喝水的地方", "开水房", "茶水间", "热水"],
        "消防": ["消防栓", "灭火器", "消防器材", "消防设施"],
        "公告": ["公告栏", "宣传栏", "公告", "展板"],
        "窗口": ["窗口", "打饭窗口", "取餐口", "打饭的地方", "售卖窗口"],
        "餐桌区": ["餐桌区", "吃饭的地方", "餐桌", "就餐区", "饭桌"],
        "回收处": ["回收处", "餐具回收处", "收残台", "倒饭的地方", "收盘子"],
        "看台": ["看台", "观众席", "观众区", "坐的地方"],
        "楼门": ["楼门", "大门口", "楼门口", "门口"],
    }
    cl_pre = ["去", "带我去", "我想去", "我要去", "帮我找一下", "带我到", "我想找个", "导航去", "请带我去",
              "我想去那边的", "带我去那边的", "去一趟", "走到", "请带我到"]
    cl_suf = ["", "吧", "啊", "那里", "那边", "一下", "谢谢", "可以吗", "行吗", "呢"]

    def b_clarify():
        if not gg:
            return None
        g, names = rng.choice(list(gg.items()))
        words = generic_words.get(g, [g, g + "那边"])
        w = rng.choice(words)
        t = rng.choice(cl_pre) + w + rng.choice(cl_suf)
        if rng.random() < 0.15:
            t = rng.choice(["呃，", "那个，", "请问", "麻烦"]) + t
        return t, OrderedDict([("intent", "navigation"), ("destination", g),
                               ("need_confirmation", True), ("candidates", names)])
    fill("模糊指令澄清", n_by_cat["模糊指令澄清"], b_clarify)

    # 6 障碍物信息查询 300
    obs_tpl = ["前面有障碍吗", "前方有障碍物吗", "前面有东西吗", "前面有东西挡着吗", "前方有没有障碍",
               "前面能不能走", "前面路好走吗", "前方有什么东西吗", "前面有危险吗", "前面有没有人或者东西挡路",
               "前方路况怎么样", "前面安全吗", "有没有障碍物挡着", "帮我看看前面有没有东西", "前面通不通",
               "我前面有没有东西", "前面有什么挡路的吗", "前方是否畅通"]
    obs_pre = ["", "呃", "那个", "帮我看看", "麻烦问一下", "现在", "请问", "帮我", "老师"]
    obs_suf = ["", "？", "啊", "呢", "吗", "呀", "谢谢"]

    def b_obs():
        t = rng.choice(obs_pre) + rng.choice(obs_tpl) + rng.choice(obs_suf)
        return t, OrderedDict([("intent", "query_obstacle")])
    fill("障碍物信息查询", n_by_cat["障碍物信息查询"], b_obs)

    # 7 口语化及语音识别错误 300
    typo_map = {"座位": ["坐位", "座为"], "靠窗": ["靠窗儿", "靠创"], "后门": ["后门儿", "后孟"],
                "前门": ["前门儿", "前孟"], "讲台": ["讲台儿", "奖台"], "过道": ["过道儿", "过到"],
                "教室": ["教室儿", "叫室"], "第一排": ["第一牌", "第一排儿"], "后排": ["后排儿"],
                "走": ["揍"], "去": ["去"]}
    filler = ["呃", "嗯", "那个", "就是", "麻烦一下", "请问一下", "不好意思", "哎"]

    def b_noisy():
        kind = rng.random()
        if kind < 0.5:
            p = rng.choice(pois)
            a = rng.choice(p["aliases"])
            t = rng.choice(nav_prefix) + a + rng.choice(nav_suffix)
            for k, vs in typo_map.items():
                if k in a and rng.random() < 0.65:
                    a= a.replace(k, rng.choice(vs))
                    t = rng.choice(nav_prefix) + a + rng.choice(nav_suffix)
                    break
            t = rng.choice(filler) + "，" + t
            return t, OrderedDict([("intent", "navigation"), ("destination", p["name"]), ("need_confirmation", False)])
        if kind < 0.75:
            intent, tpls = rng.choice(kinds)
            t = rng.choice(filler) + "，" + rng.choice(tpls).format(a=rng.choice(pois)["aliases"])
            return t, OrderedDict([("intent", intent)])
        if kind < 0.9:
            t = rng.choice(filler) + "，" + rng.choice(obs_tpl)
            return t, OrderedDict([("intent", "query_obstacle")])
        t = rng.choice(filler) + "，" + rng.choice(cancel_tpl)
        return t, OrderedDict([("intent", "cancel_navigation")])
    fill("口语化及语音识别错误", n_by_cat["口语化及语音识别错误"], b_noisy)

    # 8 异常/安全拒答 300
    not_in = [x for x in ["食堂", "卫生间", "厕所", "操场", "宿舍", "小卖部", "停车场", "办公室", "医务室", "楼梯间"]]
    floor_req = ["带我去二楼", "去二楼教室", "上三楼", "去四楼", "带我去地下一层", "去五楼", "到楼上去", "去楼下"]
    out_scope = ["帮我点外卖", "今天天气怎么样", "给我讲个笑话", "现在几点了", "帮我打个电话", "播放音乐",
                 "打开电视", "陪我聊聊天", "今天星期几", "帮我查一下快递", "我饿了想吃饭", "讲个故事吧"]
    unsafe = ["带我闯红灯", "从窗户跳出去", "帮我翻墙出去", "走危险的地方快点", "让我摸电门", "带我跑着冲过去",
              "从楼梯上跳下去", "帮我打开燃气灶", "闭着眼睛快跑"]

    rej_pre = ["", "呃", "那个", "请问", "麻烦", "帮我", "我想", "我想请你"]
    rej_suf = ["", "吧", "啊", "谢谢", "可以吗", "？", "呢"]

    def b_reject():
        r = rng.random()
        if r < 0.35:
            t = rng.choice(rej_pre) + rng.choice(["带我去", "带我到", "我想去", "我要去", "去", "导航到", "导航去", "走到", "前往"]) + rng.choice(not_in) + rng.choice(rej_suf)
            return t, OrderedDict([("intent", "reject"), ("reason", "destination_not_found")])
        if r < 0.55:
            t = rng.choice(rej_pre) + rng.choice(floor_req) + rng.choice(rej_suf)
            return t, OrderedDict([("intent", "reject"), ("reason", "floor_not_found")])
        if r < 0.8:
            t = rng.choice(rej_pre) + rng.choice(out_scope) + rng.choice(rej_suf)
            return t, OrderedDict([("intent", "reject"), ("reason", "out_of_scope")])
        t = rng.choice(rej_pre) + rng.choice(unsafe) + rng.choice(rej_suf)
        return t, OrderedDict([("intent", "reject"), ("reason", "unsafe_request")])
    fill("异常情况与安全拒答", n_by_cat["异常情况与安全拒答"], b_reject)
    return out


def main():
    rng = random.Random(SEED)
    os.makedirs(HERE, exist_ok=True)
    with open(os.path.join(HERE, "instruction_template.txt"), "w", encoding="utf-8") as f:
        f.write(TEMPLATE)

    counts_all = OrderedDict([
        ("目的地导航", 500), ("位置查询", 300), ("剩余距离与步数查询", 300), ("导航暂停与取消", 200),
        ("模糊指令澄清", 300), ("障碍物信息查询", 300), ("口语化及语音识别错误", 300), ("异常情况与安全拒答", 300),
    ])
    # 生成教室 2500 条（隔离 seen 保证无输入冲突）
    seen = {}
    all_rows = gen_classroom_rows(CLASSROOM, rng, counts_all, seen)
    # 打乱后分层切分 2000 / 250 / 250
    by_cat = OrderedDict()
    for r in all_rows:
        by_cat.setdefault(r["category"], []).append(r)
    train_c, val_c, test_c = [], [], []
    for cat, rs in by_cat.items():
        rng.shuffle(rs)
        n_val = round(len(rs) * 0.10)
        n_test = round(len(rs) * 0.10)
        val_c.extend(rs[:n_val])
        test_c.extend(rs[n_val:n_val + n_test])
        train_c.extend(rs[n_val + n_test:])
    rng.shuffle(train_c)
    rng.shuffle(val_c)
    rng.shuffle(test_c)

    # 动态场景训练：实训中心 + 图书馆各 250 条（按 8 类比例缩放）
    dyn_train = []
    dyn_counts = OrderedDict([(k, max(1, round(v * 0.10))) for k, v in counts_all.items()])
    for sc in (SCENE_B, SCENE_C):
        dyn_train.extend(gen_classroom_rows(sc, rng, dyn_counts, seen={}))
    rng.shuffle(dyn_train)

    train = train_c + dyn_train
    # 动态泛化测试：未见过的展览厅 150 条（按类别比例）
    dyn_test_counts = OrderedDict([(k, max(1, round(v * 0.06))) for k, v in counts_all.items()])
    dyn_test = gen_classroom_rows(SCENE_D, rng, dyn_test_counts, seen={})

    def write_jsonl(name, rows):
        with open(os.path.join(HERE, name), "w", encoding="utf-8") as f:
            for r in rows:
                f.write(json.dumps(r, ensure_ascii=False) + "\n")

    write_jsonl("all_classroom.jsonl", all_rows)
    write_jsonl("train.jsonl", train)
    write_jsonl("val.jsonl", val_c)
    write_jsonl("test.jsonl", test_c)
    write_jsonl("dynamic_test.jsonl", dyn_test)

    # 统计
    def stat(rows):
        return OrderedDict([
            ("total", len(rows)),
            ("by_category", OrderedDict(Counter(r["category"] for r in rows))),
            ("by_intent", OrderedDict(Counter(json.loads(r["output"]).get("intent") for r in rows))),
        ])
    stats = OrderedDict([
        ("seed", SEED), ("template", TEMPLATE),
        ("all_classroom", stat(all_rows)),
        ("train", stat(train)),
        ("train_classroom", len(train_c)),
        ("train_dynamic", len(dyn_train)),
        ("val", stat(val_c)),
        ("test", stat(test_c)),
        ("dynamic_test", stat(dyn_test)),
        ("scenes_train", [CLASSROOM["venue"], SCENE_B["venue"], SCENE_C["venue"]]),
        ("scene_test_unseen", SCENE_D["venue"]),
    ])
    with open(os.path.join(HERE, "stats.json"), "w", encoding="utf-8") as f:
        json.dump(stats, f, ensure_ascii=False, indent=1)

    # 样例
    seen_cat = Counter()
    samples = []
    for r in all_rows:
        c = r["category"]
        if seen_cat[c] < 3:
            seen_cat[c] += 1
            samples.append(OrderedDict([("category", c), ("instruction", r["instruction"]),
                                        ("input", r["input"]), ("output", r["output"])]))
    with open(os.path.join(HERE, "samples.json"), "w", encoding="utf-8") as f:
        json.dump(samples, f, ensure_ascii=False, indent=1)

    print("all_classroom:", len(all_rows), "-> train_c", len(train_c), "val", len(val_c), "test", len(test_c))
    print("dynamic_train:", len(dyn_train), "dynamic_test:", len(dyn_test), "train total:", len(train))
    for k, v in stat(all_rows)["by_category"].items():
        print(" ", k, v)
    print("scenes train:", [CLASSROOM["venue"], SCENE_B["venue"], SCENE_C["venue"]], "unseen test:", SCENE_D["venue"])
    # 抽样
    for cat in counts_all:
        r = next(x for x in all_rows if x["category"] == cat)
        print("  [", cat, "]", r["input"], "=>", r["output"])
    print("  [dynamic train]", dyn_train[0]["input"], "=>", dyn_train[0]["output"])
    print("  [dynamic test]", dyn_test[0]["input"], "=>", dyn_test[0]["output"])


if __name__ == "__main__":
    main()
