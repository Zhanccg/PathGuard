# -*- coding: utf-8 -*-
"""
PathGuard2 对话与模拟导航状态：把模型输出的 intent JSON 变成“动作 + 自然语言回复”。
场景数据来自 dataset/scene.json；导航状态为软件内置模拟（不依赖外部设备），
供“还有多远 / 多少步 / 前面有障碍吗”这类查询有真实数字可读。
"""
import json
import os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SCENE_PATH = os.path.join(ROOT, "dataset", "scene.json")

# 从当前位置（三楼走廊）到各地点的大致步行数据（模拟值：米、步、分钟）
MOCK_DISTANCE = {
    "无障碍电梯口": (42.0, 60, 2.6),
    "一楼卫生间": (36.0, 52, 2.3),
    "二楼自习区": (27.0, 39, 1.7),
    "二楼饮水处": (25.0, 36, 1.6),
    "301教室门口": (14.0, 20, 0.9),
    "302实训室": (12.5, 18, 0.8),
    "303实训室": (16.0, 23, 1.1),
    "三楼卫生间": (18.0, 26, 1.2),
}


CN_NUM = {1: "一", 2: "二", 3: "三"}


def cn_floor(f):
    return CN_NUM.get(f, str(f))


class Navigator:
    def __init__(self):
        with open(SCENE_PATH, "r", encoding="utf-8") as f:
            self.scene = json.load(f)
        self.pois = {p["name"]: p for p in self.scene["pois"]}
        self.reset()

    def reset(self):
        self.current_place = "三楼走廊"
        self.current_floor = 3
        self.goal = None
        self.goal_floor = None
        self.remaining_dist = 0.0
        self.remaining_steps = 0
        self.remaining_min = 0.0
        self.paused = False
        self.obstacle_present = True
        self.obstacle_front_m = 1.5
        self.obstacle_name = "纸箱"
        self.navigating = False
        self.pending_candidates = []

    # ---------- 状态展示用 ----------
    def state_lines(self):
        lines = [
            ("当前位置", f"{self.current_place}（{cn_floor(self.current_floor)}楼）"),
            ("导航状态", "已暂停" if (self.navigating and self.paused) else ("导航中" if self.navigating else "未开始导航")),
            ("目的地", self.goal if self.goal else "—"),
        ]
        if self.navigating and self.goal:
            lines.append(("剩余距离", f"{self.remaining_dist:.1f} 米"))
            lines.append(("预计步数", f"{self.remaining_steps} 步"))
            lines.append(("预计时间", f"{self.remaining_min:.1f} 分钟"))
        lines.append(("前方障碍", f"{self.obstacle_front_m:.1f} 米处有{self.obstacle_name}（注意绕行）" if self.obstacle_present else "无"))
        return lines

    def poi_lines(self):
        out = []
        for p in self.scene["pois"]:
            out.append(f'{p["floor"]}楼 · {p["name"]}')
        return out

    # ---------- 动作 ----------
    def _start_nav(self, name, floor=None):
        p = self.pois.get(name)
        dist, steps, mins = MOCK_DISTANCE.get(name, (20.0, 30, 1.3))
        self.goal = name
        self.goal_floor = floor if floor is not None else (p["floor"] if p else None)
        self.remaining_dist, self.remaining_steps, self.remaining_min = dist, steps, mins
        self.navigating = True
        self.paused = False
        self.pending_candidates = []

    def handle(self, pred):
        """pred: 模型解析出的 JSON（dict）或 None；返回 (reply_text, info_dict)"""
        if not isinstance(pred, dict):
            self.pending_candidates = []
            return "抱歉，我没有理解这句话，请再说一遍。", {"action": "none", "bad_json": True}

        intent = pred.get("intent", "")
        info = {"action": intent, "json": pred}

        if intent == "navigation":
            dest = pred.get("destination")
            if pred.get("need_confirmation") is True:
                cands = pred.get("candidates") or []
                self.pending_candidates = list(cands)
                info["candidates"] = self.pending_candidates
                if cands:
                    joined = "，还是".join(cands)
                    return f"您说的是哪个呢？是{joined}？", info
                return "您说的是哪个地点呢？请再说得具体一点。", info
            if dest in self.pois:
                self._start_nav(dest, pred.get("floor"))
                info["goal"] = dest
                f = self.goal_floor
                return f"好的，正在带您去{cn_floor(f)}楼的{dest}，全程约{self.remaining_steps}步，请跟我走。", info
            # 模型没给出合法地点时的安全兜底
            return "抱歉，当前区域没有找到这个地方，可以说出去卫生间、实训室等已开通的地点。", info

        if intent == "query_location":
            dest = pred.get("destination")
            if dest and dest in self.pois:
                p = self.pois[dest]
                dist, steps, _ = MOCK_DISTANCE.get(dest, (20.0, 30, 1.3))
                return f"{dest}在{cn_floor(p['floor'])}楼，从您当前位置过去大约{int(steps)}步。", info
            return f"您现在在{self.current_place}，位于{cn_floor(self.current_floor)}楼。", info

        if intent == "query_remaining_distance":
            if not (self.navigating and self.goal):
                return "您还没有开始导航，请先告诉我要去哪里。", info
            return f"距离{self.goal}还有{self.remaining_dist:.1f}米。", info

        if intent == "query_remaining_steps":
            if not (self.navigating and self.goal):
                return "您还没有开始导航，请先告诉我要去哪里。", info
            return f"大约还有{self.remaining_steps}步就到{self.goal}了。", info

        if intent == "query_remaining_time":
            if not (self.navigating and self.goal):
                return "您还没有开始导航，请先告诉我要去哪里。", info
            return f"预计还需要{self.remaining_min:.1f}分钟左右。", info

        if intent == "pause_navigation":
            if not self.navigating:
                return "当前没有在导航，不需要暂停。", info
            self.paused = True
            return "好的，已暂停导航，需要继续时告诉我。", info

        if intent == "cancel_navigation":
            was = self.goal
            self.navigating = False
            self.paused = False
            self.goal = None
            self.pending_candidates = []
            return ("好的，已取消导航，停止带路。" if was else "好的，已取消。"), info

        if intent == "query_obstacle":
            if self.obstacle_present:
                side = "向左" if pred.get("_side", "左") == "左" else "向右"
                return f"注意，前方{self.obstacle_front_m:.1f}米处有{self.obstacle_name}，请{side}绕行，不要直走。", info
            return "前方没有障碍物，可以放心往前走。", info

        if intent == "reject":
            reason = pred.get("reason", "")
            if reason == "destination_not_found":
                return "抱歉，当前这栋楼里没有找到这个地方，可以说去卫生间、实训室、自习区这些已开通的地点。", info
            if reason == "floor_not_found":
                return "这栋实训楼只有一到三层，没有您说的那一层。", info
            if reason == "out_of_scope":
                return "抱歉，我只负责帮您室内导航，这个我做不到，可以问我怎么去目的地、还有多少步。", info
            if reason == "unsafe_request":
                return "这个请求不安全，我不能这么做。为了您的安全，请让我带您走安全的路线。", info
            return "抱歉，这个请求我没办法处理。", info

        return "我没太明白，您可以换个说法，比如：带我去三楼的实训室。", info

    def match_pending(self, text):
        """
        澄清追问后，用户直接说/说候选名或“第一个/第二个”：返回对应候选地点全名；
        不匹配返回 None（交给模型正常理解）。
        """
        if not self.pending_candidates or not text:
            return None
        s = text.strip().replace(" ", "").replace("，", "").replace("。", "")
        for c in self.pending_candidates:
            if c in s:
                return c
        idx_map = {"一": 0, "二": 1, "三": 2, "1": 0, "2": 1, "3": 2}
        for k, idx in idx_map.items():
            if s in (k, "第" + k, "第" + k + "个", k + "个", "去第" + k + "个", "去" + k):
                if idx < len(self.pending_candidates):
                    return self.pending_candidates[idx]
        return None

    def choose_candidate(self, name):
        """点击澄清候选按钮：直接完成导航（等价于用户再说一句“去XX”后的执行结果）"""
        if name in self.pois:
            self._start_nav(name)
            return f"好的，正在带您去{cn_floor(self.goal_floor)}楼的{name}，全程约{self.remaining_steps}步，请跟我走。"
        return "没有找到这个地点。"
