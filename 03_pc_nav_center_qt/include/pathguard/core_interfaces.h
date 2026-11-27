#pragma once
/**
 * @file core_interfaces.h
 * @brief 成员 B (C++ 算法引擎) 与 成员 C (Qt/QML 中枢) 之间的三大纯虚接口契约
 * @note 成员 B 负责在 src/map, src/localization, src/planning 下提供具体派生类实现；
 *       成员 C 仅依赖本头文件指针进行依赖注入调用，双方可 100% 独立并行编译！
 */

#include <memory>
#include <string>
#include <vector>
#include "pathguard/core_types.h"

namespace pathguard {

/**
 * @brief 1. 多层二维栅格代价地图引擎接口 (成员 B 实现: Costmap2D)
 */
class IGridMapEngine {
public:
    virtual ~IGridMapEngine() = default;

    /** 从 map.yaml 路径加载 .pgm 并计算距离变换安全膨胀层 */
    virtual bool loadFromYaml(const std::string& yaml_file_path,
                              const AlgorithmConfig& config) = 0;

    /** 获取地图尺寸、分辨率与左下角物理原点 */
    virtual MapMetaInfo metaInfo() const = 0;

    /** 世界坐标 <-> 栅格像素行列 双向标准转换 */
    virtual GridIndex worldToGrid(double x_m, double y_m) const = 0;
    virtual Point2M gridToWorld(int col, int row) const = 0;

    /** 查询指定世界坐标是否可安全通行 (不含静态墙体、禁行膨胀核与活跃临时障碍) */
    virtual bool isTraversable(double x_m, double y_m) const = 0;

    /** 查询指定栅格的综合通行代价惩罚项 [0.0, +inf)，用于安全感知改进 A* */
    virtual double traversalPenaltyCost(int col, int row) const = 0;

    /** Bresenham 连线无碰撞检查 (同时供 PDR 穿墙拦截与 A* 视线简化调用) */
    virtual bool isSegmentCollisionFree(Point2M from, Point2M to,
                                        bool check_temporal_obs = true) const = 0;

    /** 在静态层上从 origin 沿 angle_rad 进行虚拟射线投射，返回已知墙面理论距离 (m) */
    virtual double raycastStaticWallDist(Point2M origin, double angle_rad,
                                         double max_range_m = 6.0) const = 0;

    /** 寻找距离给定穿墙点最近的安全可通行世界坐标 (用于 Map Matching 拉回) */
    virtual Point2M snapToNearestSafePoint(Point2M raw_pos) const = 0;

    /** 写入或刷新毫米波雷达检出的突发临时障碍物 (带置信度累加与 TTL) */
    virtual void upsertTemporalObstacle(double x_m, double y_m, uint64_t now_ms) = 0;

    /** 清理超过 TTL 生存期的旧临时障碍物 */
    virtual void decayTemporalObstacles(uint64_t now_ms) = 0;

    /** 一键清空全部临时障碍物 */
    virtual void clearTemporalObstacles() = 0;

    /** 导出当前活跃的所有临时障碍物中心坐标 (供 QML 大屏与鸿蒙端绘制红块) */
    virtual std::vector<DetectedObstacle> activeTemporalObstacles() const = 0;

    /** 获取原始静态层灰度数组 (size = width * height, 供成员 C MapQuickItem 生成底图纹理) */
    virtual const std::vector<uint8_t>& rawStaticPixels() const = 0;
};

/**
 * @brief 2. 导盲杖姿态解耦 + PDR 航位推算 + 地图匹配融合定位接口 (成员 B 实现: CanePdrEngine)
 */
class ILocalizationEngine {
public:
    virtual ~ILocalizationEngine() = default;

    /** 在起点标定垫重置位置并对齐初始地图航向 (记录当前 JY61P Yaw 零偏) */
    virtual void resetAndCalibrate(double start_x_m, double start_y_m,
                                   double init_map_yaw_rad,
                                   double current_jy61p_yaw_deg) = 0;

    /** 热更新 Weinberg 系数与雷达安装倾角等参数 */
    virtual void updateConfig(const AlgorithmConfig& config) = 0;

    /** 输入一帧 50Hz 导盲杖 IMU+雷达数据，输出修正后位姿、步态波形及突发障碍落点 */
    virtual LocalizationOutput update(const CaneImuRadarSample& sample,
                                      const IGridMapEngine& map) = 0;

    /** 获取当前最新位姿估计 */
    virtual PoseEstimate currentPose() const = 0;
};

/**
 * @brief 3. 安全感知改进 A* 全局规划与局部动态避障重规划接口 (成员 B 实现: SafetyAStarPlanner)
 */
class IPathPlanner {
public:
    virtual ~IPathPlanner() = default;

    /** 执行安全代价改进 8 邻域 A* 搜索并输出视线简化后的关键路标点 */
    virtual NavPlanResult plan(const PoseEstimate& start_pose,
                               Point2M goal_pos,
                               const IGridMapEngine& map,
                               bool is_replan = false) = 0;

    /** 检查当前剩余路标折线是否被新注入的临时障碍物阻挡，或用户偏离航线超限 */
    virtual bool shouldReplan(const PoseEstimate& current_pose,
                              const std::vector<Point2M>& current_waypoints,
                              const IGridMapEngine& map) const = 0;

    /** 在无需重规划的常规行走帧中，计算下一路标转向提示、剩余距离与距离分级震动模式 */
    virtual GuidanceOutput computeGuidance(const PoseEstimate& current_pose,
                                           const std::vector<Point2M>& current_waypoints,
                                           double front_radar_horiz_dist_m) = 0;
};

/** 工厂函数声明 (由成员 B 在各自模块实现，供成员 C AppController 创建实例) */
std::unique_ptr<IGridMapEngine> CreateGridMapEngine();
std::unique_ptr<ILocalizationEngine> CreateLocalizationEngine(const AlgorithmConfig& cfg);
std::unique_ptr<IPathPlanner> CreatePathPlanner(const AlgorithmConfig& cfg);

}  // namespace pathguard
