# -*- coding: utf-8 -*-
"""按「最终地点名单」生成 PathGuard2 训练/验证/测试数据（配合 poi_pool.json 使用）。

用法（在 dataset_classroom 目录）：
    python build_dataset_from_pool.py --spec my_scene.txt --out ../dataset_final
    python build_dataset_from_pool.py --spec my_scene.json --out ../dataset_final

名单文件 my_scene.txt 格式（UTF-8）：
    场地: 教室
    教室前门 | 前门, 大门, 教室入口
    讲台
    靠窗座位区 | 靠窗, 窗边, 靠窗座位
    后排座位区
    ...
说明：
  - 每行一个地点：第一列是「规范全名」（模型要输出的目标 / 现场 scene_meta 里的名字），
    竖线后面是可选的口语别称（逗号或顿号分隔）；没性别称时会从 poi_pool.json 里同名地点继承。
  - 场地名会写进 instruction 和统计。
  - 类别配比固定沿用队友方案 8 类（500/300/300/200/300/300/300/300=2500）；
    另加 500 行动态场景样本（从 poi_pool 的其他场景随机抽 4 个，各 125 行），
    以及 150 行未见场景泛化测试（3 个场景 × 50 行）。
  - 数据会写到 --out 指定的目录（默认 ../dataset_final），不会改动 dataset_classroom 现有文件。
"""
import argparse
import json
import os
import random
import re
import sys
from collections import Counter, OrderedDict

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import build_dataset as bd  # noqa: E402

COUNTS = OrderedDict([
    ("目的地导航", 500), ("位置查询", 300), ("剩余距离与步数查询", 300), ("导航暂停与取消", 200),
    ("模糊指令澄清", 300), ("障碍物信息查询", 300), ("口语化及语音识别错误", 300), ("异常情况与安全拒答", 300),
])


def load_pool():
    path = os.path.join(HERE, "poi_pool.json")
    scenes = json.load(open(path, encoding="utf-8"))["scenes"]
    by_name = {}
    for sc in scenes:
        for p in sc["pois"]:
            by_name.setdefault(p["name"], p)
    return scenes, by_name


def parse_spec(path, by_name):
    if path.lower().endswith(".json"):
        d = json.load(open(path, encoding="utf-8"))
        venue = d.get("venue") or d.get("sceneName") or "自定义场景"
        pois = []
        for p in d.get("pois", []):
            if isinstance(p, str):
                p = {"name": p}
            name = p["name"].strip()
            pool_p = by_name.get(name, {})
            al = p.get("aliases") or pool_p.get("aliases") or [name]
            al = [name] + [a for a in al if a != name]
            poi = {"name": name, "aliases": list(dict.fromkeys(al))}
            g = p.get("generic") or pool_p.get("generic")
            if g:
                poi["generic"] = g
            pois.append(poi)
        return {"venue": venue, "pois": pois}

    text = open(path, encoding="utf-8").read().splitlines()
    venue = "自定义场景"
    pois = []
    for line in text:
        s = line.strip()
        if not s or s.startswith("#"):
            continue
        m = re.match(r"^(?:场地|场景|scene|venue)\s*[:：]\s*(.+)$", s, re.I)
        if m:
            venue = m.group(1).strip()
            continue
        parts = re.split(r"[|｜]", s, maxsplit=1)
        name = parts[0].strip()
        if not name:
            continue
        pool_p = by_name.get(name, {})
        al = []
        if len(parts) > 1 and parts[1].strip():
            al = [x.strip() for x in re.split(r"[，,、/]", parts[1]) if x.strip()]
        elif pool_p.get("aliases"):
            al = list(pool_p["aliases"])
        al = [name] + [a for a in al if a != name]
        poi = {"name": name, "aliases": list(dict.fromkeys(al))}
        g = pool_p.get("generic")
        if g:
            poi["generic"] = g
        pois.append(poi)
    if len(pois) < 2:
        raise SystemExit("名单里至少要有 2 个地点；每行格式：规范全名 | 别名1, 别名2")
    return {"venue": venue, "pois": pois}


def make_scene_from_pool(venue_obj, rng, k=8):
    """从 poi_pool 的一个场景里取 k 个地点组成动态场景：
    必须带一个 >=2 个成员的泛称组（保证“模糊澄清”类样本能生成），其余优先选 ★ 点位。"""
    pois = list(venue_obj["pois"])
    groups = {}
    for p in pois:
        if p.get("generic"):
            groups.setdefault(p["generic"], []).append(p)
    multi = [(g, vs) for g, vs in groups.items() if len(vs) >= 2]
    chosen = []
    if multi:
        # 挑“成组人数多 + 组员带 star”的组
        multi.sort(key=lambda x: (sum(1 for p in x[1] if p.get("star")), len(x[1])), reverse=True)
        g, vs = multi[0]
        chosen.extend(vs[:min(len(vs), 4)])
    chosen_names = {p["name"] for p in chosen}
    rest = [p for p in pois if p["name"] not in chosen_names]
    rest.sort(key=lambda p: (0 if p.get("star") else 1))
    # star 优先，组内再随机
    rng.shuffle(rest)
    rest.sort(key=lambda p: 0 if p.get("star") else 1)
    for p in rest:
        if len(chosen) >= k:
            break
        chosen.append(p)
    out = []
    for p in chosen[:k]:
        q = {"name": p["name"], "aliases": list(p["aliases"])}
        if p.get("generic"):
            q["generic"] = p["generic"]
        out.append(q)
    return {"venue": venue_obj["venue"], "pois": out}


def write_jsonl(path, rows):
    with open(path, "w", encoding="utf-8") as f:
        for r in rows:
            f.write(json.dumps(r, ensure_ascii=False) + "\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--spec", default="", help="最终地点名单文件（txt 或 json）；不传用内置 8 点教室")
    ap.add_argument("--out", default=os.path.join(HERE, "..", "dataset_final"))
    ap.add_argument("--seed", type=int, default=42)
    ap.add_argument("--dynamic-train-rows", type=int, default=500)
    ap.add_argument("--dynamic-test-rows", type=int, default=150)
    args = ap.parse_args()

    out_dir = os.path.abspath(args.out)
    os.makedirs(out_dir, exist_ok=True)
    rng = random.Random(args.seed)
    scenes, by_name = load_pool()

    if args.spec:
        main_scene = parse_spec(args.spec, by_name)
    else:
        # 默认：教室推荐 8 点（与现有 dataset_classroom 的 CLASSROOM 一致）
        main_scene = json.loads(json.dumps(bd.CLASSROOM))

    with open(os.path.join(out_dir, "instruction_template.txt"), "w", encoding="utf-8") as f:
        f.write(bd.TEMPLATE)

    seen = {}
    all_rows = bd.gen_classroom_rows(main_scene, rng, COUNTS, seen)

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
    rng.shuffle(train_c); rng.shuffle(val_c); rng.shuffle(test_c)

    # 动态场景：用 poi_pool 里不同于主场景场地的分类
    other_venues = [s for s in scenes if s["venue"] != main_scene["venue"] and "通用补充" not in s["venue"]]
    rng.shuffle(other_venues)
    dyn_train_scenes = other_venues[:4]
    dyn_test_scenes = other_venues[4:7]
    if not dyn_test_scenes:
        dyn_test_scenes = other_venues[:3]

    def rows_for_scene(scene, total_rows):
        # 按 8 类配比缩放到 total_rows（至少每类 1 条）
        scale = total_rows / 2500.0
        cnts = OrderedDict((k, max(1, round(v * scale))) for k, v in COUNTS.items())
        return bd.gen_classroom_rows(scene, rng, cnts, seen={})

    dyn_train = []
    per = max(1, args.dynamic_train_rows // max(1, len(dyn_train_scenes)))
    for v in dyn_train_scenes:
        sc = make_scene_from_pool(v, rng, k=8)
        dyn_train.extend(rows_for_scene(sc, per))
    dyn_test = []
    per_t = max(1, args.dynamic_test_rows // max(1, len(dyn_test_scenes)))
    for v in dyn_test_scenes:
        sc = make_scene_from_pool(v, rng, k=8)
        dyn_test.extend(rows_for_scene(sc, per_t))

    train = train_c + dyn_train
    rng.shuffle(train)

    write_jsonl(os.path.join(out_dir, "all_main.jsonl"), all_rows)
    write_jsonl(os.path.join(out_dir, "train.jsonl"), train)
    write_jsonl(os.path.join(out_dir, "val.jsonl"), val_c)
    write_jsonl(os.path.join(out_dir, "test.jsonl"), test_c)
    write_jsonl(os.path.join(out_dir, "dynamic_test.jsonl"), dyn_test)
    with open(os.path.join(out_dir, "main_scene.json"), "w", encoding="utf-8") as f:
        json.dump(main_scene, f, ensure_ascii=False, indent=1)
    with open(os.path.join(out_dir, "stats.json"), "w", encoding="utf-8") as f:
        json.dump({
            "seed": args.seed, "venue": main_scene["venue"], "template": bd.TEMPLATE,
            "main_total": len(all_rows), "train": len(train), "train_main": len(train_c),
            "train_dynamic": len(dyn_train), "val": len(val_c), "test": len(test_c),
            "dynamic_test": len(dyn_test),
            "main_pois": [p["name"] for p in main_scene["pois"]],
            "dyn_train_scenes": [v["venue"] for v in dyn_train_scenes],
            "dyn_test_scenes": [v["venue"] for v in dyn_test_scenes],
            "by_category": dict(Counter(r["category"] for r in all_rows)),
        }, f, ensure_ascii=False, indent=1)

    print("OUT:", out_dir)
    print("main scene:", main_scene["venue"], "POIs:", [p["name"] for p in main_scene["pois"]])
    print("rows: all", len(all_rows), "train", len(train), "(main", len(train_c), "+ dynamic", len(dyn_train), ")",
          "val", len(val_c), "test", len(test_c), "dynamic_test", len(dyn_test))
    print("dyn_train scenes:", [v["venue"] for v in dyn_train_scenes],
          "| dyn_test scenes:", [v["venue"] for v in dyn_test_scenes])
    # 抽查样例
    for r in all_rows[:3]:
        print(" sample:", r["input"], "=>", r["output"])
    if dyn_train:
        print(" dyn sample:", dyn_train[0]["input"], "=>", dyn_train[0]["output"])


if __name__ == "__main__":
    main()
