# 气腔-外骨骼材料协同优化（Co-Design）

[English](../../en-US/theory/codesign.md)

> 本文档阐述 MorphOpt 框架中气动软体机器人的气腔形状与外部骨架材料的**协同优化方法**。该方法在变形形态优化（TRO2023Morph）的基础上，引入基于 SIMP 的材料拓扑优化，并结合偏置壳单元技术实现薄壁气腔的高效仿真，形成一套完整的气-固耦合协同设计流程。
>
> **文档结构**：Part I（§1–§6）阐述理论动机与方法设计；Part II（§7–§11）聚焦实现细节与代码。

---

## 目录

<!-- docs:toc depth=1 -->

**Part I — 理论与方法**

- [1 研究动机与设计思路](#section-研究动机与设计思路)
- [2 几何建模：可变形气腔与偏置壁面](#section-几何建模可变形气腔与偏置壁面)
- [3 外骨骼材料设计：SIMP 拓扑优化](#section-外骨骼材料设计simp-拓扑优化)
- [4 正则化方法：抑制低密度区零能模式](#section-正则化方法抑制低密度区零能模式)
- [5 形状-材料联合优化模型](#section-形状-材料联合优化模型)
- [6 协同约束](#section-协同约束)

**Part II — 实现细节**

- [7 代码架构总览](#section-代码架构总览)
- [8 关键实现细节](#section-关键实现细节)
- [9 数值流程](#section-数值流程)
- [10 完整代码示例](#section-完整代码示例)
- [11 参考文献](#section-参考文献)

<!-- /docs:toc -->

---

# Part I — 理论与方法

---

<a id="section-研究动机与设计思路"></a>

## 1 研究动机与设计思路

<a id="section-问题背景"></a>

### 1.1 问题背景

气动软体机器人的变形响应由**气腔几何**与**壁面刚度分布**共同决定。气腔几何影响压力载荷的作用位置与方向，壁面刚度分布影响结构柔度、变形模式及载荷传递。协同设计同时调整两类设计变量，以满足运动与承载要求。

单一材料设计中的变形能力与承载能力存在权衡：

- 较低的材料刚度允许较大变形，但可能降低承载能力与稳定性。
- 较高的材料刚度提高变形约束，也可能限制驱动位移。
- 空间均匀的刚度分布限制局部柔顺性与支撑性能的独立调节。

气腔形状与材料空间分布的联合优化扩大了可调设计变量的范围。局部刚度的调整改变结构约束与柔顺区域的分布，并与气腔几何共同影响目标变形。

<a id="section-双层协同设计"></a>

### 1.2 双层协同设计

双层协同设计包含密封壁与外骨骼两类结构区域，其网格、材料及设计变量定义如下：



| 层级 | 网格类型 | 材料 | 功能 | 设计变量 |
|------|---------|------|------|---------|
| 内腔 | （空腔） | — | 气压驱动 | — |
| 密封壁 | C3D6 楔形单元（CPGEO 内侧） | 均匀软材料 | 承受气压、密封、传递载荷 | 跟随 CPGEO 形状（无独立变量） |
| **CPGEO 分界面** | — | — | **C3D4/C3D6 交界** | **腔体形状 $\mathbf{\Phi}_G$** |
| 外骨骼 | C3D4 四面体（CPGEO 外侧） | SIMP 变密度 | 约束变形、放大运动 | 密度场 $\mathbf{\Phi}_M$ |

<a id="section-数值问题与处理方法"></a>

### 1.3 数值问题与处理方法

| 挑战 | 解决方案 | 代码位置 |
|------|---------|---------|
| 薄壁密封层需精确仿真 | **偏置壳单元**：CPGEO 曲面 + 法向偏置 → C3D6 楔形元 | `codesign/offset_boundary_part.py` |
| 外骨骼需大范围拓扑优化 | **SIMP + BSP 场参数化** + **RAMP 惩罚插值** | `simp/simpmaterial.py` |
| 低密度区零能模式导致数值不稳定 | **Fskew 正则化**：惩罚位移二阶梯度反对称分量 + 逐高斯点自适应惩罚 | `simpmaterial.py` |
| 壳结构在优化中可能自交或畸变 | **内凹曲率约束** + **偏移面最小距离约束** | `codesign/constraints.py` |

<a id="section-问题形式化"></a>

### 1.4 问题形式化

联合优化目标是在气腔几何 $\mathbf{\Phi}_G$ 和材料密度场 $\mathbf{\Phi}_M$ 上优化系统的变形响应，同时满足平衡方程和可制造性约束。目标函数 $\mathcal{J}$ 可根据具体任务灵活定义，例如：

- **位移驱动**：最大化或匹配指定点的位移/转角
- **刚度驱动**：通过系统平衡态的**切线刚度矩阵**（Jacobian）调控特定方向的柔顺性或承载能力
- **能量驱动**：最大化气压驱动下释放的应变能（做功）
- **多目标组合**：上述目标的加权和

一般形式为：

$$
\min_{\mathbf{\Phi}_G, \mathbf{\Phi}_M} \mathcal{J}\bigl(\mathbf{u}(\mathbf{\Phi}_G,\mathbf{\Phi}_M),\; \mathbf{K}_T(\mathbf{\Phi}_G,\mathbf{\Phi}_M)\bigr), \quad \text{s.t.} \quad \mathbf{R}(\mathbf{u}, \mathbf{\Phi}_G, \mathbf{\Phi}_M) = \mathbf{0}
$$

其中 $\mathbf{u}$ 为位移场，$\mathbf{K}_T = \partial\mathbf{R}/\partial\mathbf{u}$ 为切线刚度矩阵（Jacobian），$\mathbf{R} = \mathbf{0}$ 为静力平衡方程。

---

<a id="section-几何建模可变形气腔与偏置壁面"></a>

## 2 几何建模：可变形气腔与偏置壁面

<a id="section-整体架构"></a>

### 2.1 整体架构

CPGEO 球面映射闭曲面定义了**C3D4 实体域与 C3D6 密封壁的分界面**。密封壁由 CPGEO 曲面沿**法向向内偏置**生成，使用 C3D6 楔形单元层叠构成薄壁气腔；CPGEO 曲面外侧则填充 C3D4 四面体网格，用于 SIMP 外骨骼拓扑优化。

```
完整的有限元模型（从内到外）=
  气腔（空腔）
  + C3D6 楔形单元层（偏置壳壁，均匀软材料，确保密封）
  + CPGEO 分界面 ← 控制点 $\mathbf{\Phi}_G$ 定义此界面形状
  + C3D4 四面体网格（实体域，SIMP 变密度外骨骼）
```

<a id="section-壳单元构建流程"></a>

### 2.2 壳单元构建流程

偏置壳的构建以 CPGEO 分界面为起点，向**气腔侧（法向反向）**偏移生成密封壁：

1. **基底层提取**：将 CPGEO 分界面上的网格节点作为密封壁的基层（layer 0）
2. **层叠偏移**：对每一层 $l = 1, \dots, N_{\text{layer}}$，沿法向向内偏移生成新节点：
   $$
   \mathbf{x}^{(l)}_i = \mathbf{x}^{(0)}_i - \frac{l}{N_{\text{layer}}} \cdot t \cdot \mathbf{n}_i
   $$
   其中 $t$ 为密封壁总厚度，$\mathbf{n}_i$ 为基层节点处的单位法向量（指向 C3D4 侧）
3. **构建楔形单元**：连接相邻层节点，生成 C3D6 楔形单元，并在最内层创建偏移表面用于气压加载

<a id="section-法向量计算"></a>

### 2.3 法向量计算

法向量由 CPGEO 曲面参数化 $\mathbf{r}(u,v)$ 的切向量叉积解析给出：

$$
\mathbf{n} = \frac{\partial \mathbf{r}}{\partial u} \times \frac{\partial \mathbf{r}}{\partial v}
$$

网格生成和灵敏度分析共用同一套解析法向量，保证了形状灵敏度的连续性。

<a id="section-装配体修改计算图保持"></a>

### 2.4 装配体修改（计算图保持）

每次灵敏度评估时，需要将目标对壳层节点坐标的梯度反向传播到 CPGEO 控制点。为此，在梯度计算前**重建偏置节点坐标的计算图**：

$$
\mathbf{x}^{(l)}_i(\mathbf{\Phi}_G) = \mathbf{x}^{(0)}_i(\mathbf{\Phi}_G) - \alpha_l \cdot t \cdot \mathbf{n}_i(\mathbf{\Phi}_G)
$$

其中负号表示向气腔侧（法向反向）偏移。整个链条（CPGEO 控制点 $\to$ 分界面节点 $\to$ 法向量 $\to$ 偏置节点）通过自动微分保持连接，使得后续伴随法可以正确反传梯度。实现细节见 §8.1。

<a id="section-负高斯权重检测"></a>

### 2.5 负高斯权重检测

偏置壳单元可能出现几何畸变导致高斯权重为负，此时程序会报错并提示检查网格质量。

---

<a id="section-外骨骼材料设计simp-拓扑优化"></a>

## 3 外骨骼材料设计：SIMP 拓扑优化

<a id="section-b-样条材料场参数化"></a>

### 3.1 B 样条材料场参数化

材料密度场采用 B 样条场（BSP）参数化，与几何参数化使用同一套底层技术。控制点 $\mathbf{\Phi}_M$ 通过 B 样条基函数映射到任意空间点，得到**设计场值** $\chi(\mathbf{x})$：

$$
\chi(\mathbf{x}) = \sum_{i,j,k} N_i(x) N_j(y) N_k(z) \cdot (\mathbf{\Phi}_M)_{ijk}
$$

其中 $N_i, N_j, N_k$ 为三个方向上的 B 样条基函数。$\chi$ 的取值范围无约束（$-\infty < \chi < \infty$），需经后续映射转化为物理密度。

<a id="section-设计场到密度的映射"></a>

### 3.2 设计场到密度的映射

设计场值 $\chi(\mathbf{x})$ 首先通过 Sigmoid 函数映射到 $(0, 1)$：

$$
\rho_{\text{raw}}(\mathbf{x}) = \frac{1}{1 + e^{-\chi(\mathbf{x})}}
$$

然后经 **RAMP（Rational Approximation of Material Properties）** 惩罚得到有效密度比：

$$
\rho_{\text{eff}} = \frac{\rho_{\text{raw}}}{1 + p (1 - \rho_{\text{raw}})}, \quad p = 8
$$

RAMP 相比传统幂律 SIMP 的优势在于：其在 $\rho_{\text{raw}} \to 0$ 时梯度更大，能更有效抑制中间密度。

最终材料模量为：

$$
\mu(\mathbf{x}) = \rho_{\text{eff}} \cdot (\mu_{\max} - \mu_{\min}) + \mu_{\min}
$$

$$
\kappa(\mathbf{x}) = \rho_{\text{eff}} \cdot (\kappa_{\max} - \kappa_{\min}) + \kappa_{\min}
$$

其中 $\mu_{\min} = \mu_{\max} \cdot \text{simp\_ratio\_min}$ 为避免数值奇异。

<a id="section-计算图完整性空间导数代理"></a>

### 3.3 计算图完整性：空间导数代理

SIMP 密度场通过 BSP 场查询得到设计场值：$\chi(\mathbf{x}_g) = \sum N(\mathbf{x}_g) \cdot \mathbf{\Phi}_M$，其中 $\mathbf{x}_g$ 为高斯点坐标。再经 Sigmoid 和 RAMP 映射得到有效密度 $\rho(\chi)$。当气腔几何 $\mathbf{\Phi}_G$ 变化时，分界面附近的网格节点随之移动，导致其对应的高斯点位置 $\mathbf{x}_g(\mathbf{\Phi}_G)$ 也发生改变。这意味着设计场值 $\chi$ 实际上同时依赖于两类设计变量：

$$
\chi\bigl(\mathbf{x}_g(\mathbf{\Phi}_G),\; \mathbf{\Phi}_M\bigr)
$$

然而在标准的 BSP 场查询中，$\mathbf{x}_g$ 被视为常数（仅 $\mathbf{\Phi}_M$ 参与计算图），$\partial\chi/\partial\mathbf{\Phi}_G$ 这一路径被截断，导致自动微分给出的灵敏度**不完整**——几何变化对材料场的影响被遗漏。

密度插值通过**一阶空间导数代理修正**补充该梯度路径，其近似形式由泰勒展开得到：

$$
\Delta\chi \approx \frac{\partial\chi}{\partial\mathbf{x}} \cdot \Delta\mathbf{x}(\mathbf{\Phi}_G)
$$

其中 $\partial\chi/\partial\mathbf{x}$ 由 BSP 场的空间导数解析给出，$\Delta\mathbf{x}$ 由几何控制点变化引起。修正项在计算图中保持连接，确保 $\chi$（进而 $\rho$）对 $\mathbf{\Phi}_G$ 的敏感性被正确反传，从而保证伴随法灵敏度结果的完整性。

<a id="section-材料分配流程"></a>

### 3.4 材料分配流程

每次 FEA 求解前，标准 C3D4 单元被替换为嵌入正则化的自定义单元，根据高斯点位置查询密度场，为每个积分点分配独立的材料属性 $\mu(\mathbf{x}), \kappa(\mathbf{x})$ 和惩罚因子 $p(\mathbf{x})$（见 §4.2）。壳单元（C3D6）则分配均匀的软材料参数。具体实现见 §8.2。

---

<a id="section-正则化方法抑制低密度区零能模式"></a>

## 4 正则化方法：抑制低密度区零能模式

<a id="section-问题动机"></a>

### 4.1 问题动机

在 SIMP 拓扑优化中，低密度区域的单元（$\rho \to 0$）刚度极低，容易产生**零能模式**（hourglass mode）—— 即单元在不产生应变能的情况下发生畸变。这会导致：
- 刚度矩阵奇异或病态
- 位移场出现非物理的锯齿振荡
- 灵敏度信息失真，优化收敛困难

为抑制此类模式，MorphOpt 提供了三种正则化策略，均通过惩罚位移二阶梯度来实现，并采用**每个高斯点独立的自适应惩罚系数**。

<a id="section-自适应惩罚因子"></a>

### 4.2 自适应惩罚因子

惩罚因子 $p(\mathbf{x})$ 控制在每个高斯点处正则化能量的强度。该因子通过设计场 $\chi$ 的平滑映射逐点计算。过渡区间定义在 $\chi$ 的**负半轴**（$\chi_{\min}=-6,\;\chi_{\max}=-5$），确保惩罚仅作用于弱材料区域：

$$
p(\mathbf{x}) = p_0 \cdot S\!\left(\frac{\chi_{\max} - \chi(\mathbf{x})}{\chi_{\max} - \chi_{\min}}\right), \quad S(\xi) = 6\xi^5 - 15\xi^4 + 10\xi^3
$$

其中 $S$ 为 Smoothstep 函数（$\mathcal{C}^1$ 连续），$p_0$ 为基准惩罚系数。该设计基于物理直觉：
- **实体区**（$\chi \gg 0$，$\rho \to 1$）：材料刚度大，零能模式不易出现 → $p \approx 0$
- **弱材料区**（$\chi \approx -5 \sim -6$，$\rho \ll 1$）：刚度极低，零能模式风险高 → $p$ 从 $0$ 光滑过渡到 $p_0$
- **void 区**（$\chi \ll -6$，$\rho \to 0$）：完全惩罚 → $p \approx p_0$

---

<a id="section-fskew-正则化"></a>

### 4.3 Fskew 正则化

<a id="section-原理"></a>

#### 4.3.1 原理

Fskew 正则化惩罚位移二阶梯度的**反对称分量**。零能模式通常伴随位移场的高频空间振荡；该正则项通过反对称二阶梯度表征相应振荡，并保留物理变形中的对称分量（如弯曲应变梯度）。

定义位移二阶梯度张量：

$$
U_{,ijk} = \frac{\partial^2 u_i}{\partial x_j \partial x_k}
$$

其关于后两个指标 $j, k$ 的反对称分量为：

$$
F^{\text{skew}}_{ijk} = U_{,ijk} - U_{,ikj}
$$

正则化能量为：

$$
E_{\text{reg}} = \int_{\Omega} p(\mathbf{x}) \; F^{\text{skew}}_{ijk} F^{\text{skew}}_{ijk} \,\mathrm{d}\Omega
$$

其中 $p(\mathbf{x})$ 为逐高斯点的空间变化惩罚系数（§3.4），低密度区自动增大，高密度区自动归零。

实现中，正则化能量在单元 `potential_Energy()` 中叠加到超弹性应变能之上，同时 `_get_EpdUe_EpdUe2()` 给出了对应的内力（一阶变分）和切线刚度（二阶变分）修正。具体代码见 §8.3。

<a id="section-fgrad-正则化备选"></a>

### 4.4 Fgrad 正则化（备选）

直接惩罚位移二阶梯度的**完整 Frobenius 范数**（而非仅反对称部分）：

$$
E_{\text{reg}}^{\text{Fgrad}} = \int_{\Omega} p(\mathbf{x}) \; U_{,ijk} U_{,ijk} \,\mathrm{d}\Omega
$$

该方法对弯曲变形中的线性应变梯度也会惩罚，对物理变形的侵入性略高于 Fskew。

<a id="section-huhu_lulu-正则化试验性"></a>

### 4.5 HuHu\_LuLu 正则化（试验性）

`SIMPElementHuHu_LuLu` 仅惩罚位移二阶梯度的**迹（体积分量）**，等价于保留偏量部分以最小化对物理弯曲的干扰：

$$
E_{\text{reg}}^{\text{dev}} = \frac{1}{2} \int_{\Omega} p(\mathbf{x}) \left[ \sum_{i,j,k} (U_{,ijk})^2 - \frac{1}{3} \sum_{i,j} \Bigl( \sum_{k} U_{,ijk} \Bigr)^2 \right] \mathrm{d}\Omega
$$

其物理意义类似于弹性力学中将应变分解为体积和偏量部分。零能模式主要表现为等体积畸变（偏量主导），因此以偏量为目标的 Fskew 仍是最高效的选择。

---

<a id="section-单元组合与默认选择"></a>

### 4.6 单元组合与默认选择

默认单元组合为 `C3D10 + Fskew`。各选项及适用场景见 §8.3 中的代码实现与表格。所有正则化方法均支持每个高斯点独立的惩罚因子（§4.2）。

---

<a id="section-形状-材料联合优化模型"></a>

## 5 形状-材料联合优化模型

<a id="section-设计变量"></a>

### 5.1 设计变量

联合优化问题的设计变量包含两类：

| 类别 | 符号 | 描述 | 维度 | 更新器 |
|-----|------|------|------|--------|
| 气腔控制点 | $\mathbf{\Phi}_G$ | 球面映射 CPGEO 的控制点坐标 | $\mathbb{R}^{N_G \times 3}$ | `UpdaterBoundaryPart` |
| 材料密度场控制点 | $\mathbf{\Phi}_M$ | BSP 场控制点（密度值） | $\mathbb{R}^{N_M}$ | `UpdaterSIMPMaterial` |

<a id="section-目标函数"></a>

### 5.2 目标函数

典型的目标函数是最大化结构刚度（最小化总势能）或最大化做功（如扭转释放能量），可包含多工况加权：

$$
\mathcal{J} = \sum_{s=1}^{N_s} w_s \cdot \Pi_s(\mathbf{u}_s, \mathbf{\Phi}_G, \mathbf{\Phi}_M)
$$

体积分数 $\bar\rho = \frac{\int_\Omega \rho(\mathbf{x}) \, \mathrm{d}\Omega}{\int_\Omega \mathrm{d}\Omega}$ 可作为约束或惩罚项嵌入目标。

<a id="section-联合更新策略"></a>

### 5.3 联合更新策略

在每一步优化中，两类设计变量**共享同一组有限元分析结果**，但分别执行各自的子优化。总梯度 $\nabla_{\mathbf{\Phi}}\mathcal{J}$ 通过伴随法一次性求得，然后按变量索引导出：

$$
\nabla_{\mathbf{\Phi}_G}\mathcal{J} \longrightarrow \text{UpdaterBoundaryPart} \quad \text{(L-BFGS + 几何约束)}
$$
$$
\nabla_{\mathbf{\Phi}_M}\mathcal{J} \longrightarrow \text{UpdaterSIMPMaterial} \quad \text{(L-BFGS + 材料约束)}
$$

两个子优化交替或并行更新各自的设计变量，进入下一轮迭代。

---

<a id="section-协同约束"></a>

## 6 协同约束

协同优化需要处理两类特有的几何约束，确保壳结构的可制造性和数值稳定性。

<a id="section-内凹曲率约束inwardcurvatureradius"></a>

### 6.1 内凹曲率约束（InwardCurvatureRadius）

偏置壳由气腔表面沿法向偏移得到。若气腔表面的**内凹曲率**过大，偏移面将产生自交，导致网格畸变。

约束定义为：

$$
k_{\text{inward}} \leq \frac{1}{t_{\text{eff}}}, \quad t_{\text{eff}} = t + m_{\text{ratio}} \cdot t + m_{\text{abs}}
$$

其中 $k_{\text{inward}} = \max(k_1^+, k_2^+)$ 取正主曲率（仅内凹方向），$t$ 为壳厚度。主曲率通过对曲面第一、第二基本形式求解形状算子的特征值得出。


<a id="section-偏移面最小距离约束offsetsurfaceminthickness"></a>

### 6.2 偏移面最小距离约束（OffsetSurfaceMinThickness）

偏置壳的外表面在变形过程中可能与自身发生碰撞。该约束在偏移面上构建邻域图，约束相邻面片的距离不小于最小厚度。

初始化时通过 KD-Tree 搜索偏移面上的邻居对；每次调用时根据法向夹角动态调整最小距离，并使用指数增强的障碍函数施加惩罚：

$$
\mathcal{L}_{\text{dist}} = \sum_{(i,j) \in \mathcal{N}} \text{penalty}\bigl(d_{ij},\; d_{\min} \cdot \text{opposition}_{ij}\bigr)
$$

<a id="section-几何约束汇总"></a>

### 6.3 几何约束汇总

MorphOpt codesign 中的约束体系：

| 约束 | 类名 | 作用 | 论文对应 |
|-----|------|------|---------|
| 内凹曲率 | `InwardCurvatureRadius` | 限制气腔内凹曲率 ≤ 1/厚度 | TRO2023 §IV-B |
| 偏移面距离 | `OffsetSurfaceMinThickness` | 防止偏移外表面自交 | 新增 |
| 曲面光顺 | `Fairness` | 切向角 + 切向量均匀性 | TRO2023 §IV-C |
| 曲面间距离 | `Distance` | 表面间最小距离 | TRO2023 §IV-A |
| 设计域边界 | `Cylinder` / `MinRadius` | 约束在设计域内 | TRO2023 §IV |
| 材料密度范围 | `MinValue` / `MaxValue` | $\rho \in [0.001, 0.999]$ | SIMP 标准 |

---

# Part II — 实现细节

---

<a id="section-代码架构总览"></a>

## 7 代码架构总览

<a id="section-文件组织"></a>

### 7.1 文件组织

```
morphopt/
├── codesign/
│   ├── __init__.py
│   ├── offset_boundary_part.py ← 偏置壳构建、法向量、modify_assembly
│   ├── update_offset_boundary_part.py ← 偏置 Part 更新器
│   └── constraints.py     ← InwardCurvatureRadius / OffsetSurfaceMinThickness
├── optcore/
│   ├── modelparams/materials/
│   │   ├── base_material.py
│   │   ├── homogeneous_material.py
│   │   └── models.py
│   ├── modelparams/materialsparams.py ← MaterialsParams 聚合
│   ├── updaters/materials/
│   │   └── objectivefuncs/  ← Sensitivity、DensityFieldMinimize
│   └── solver.py           ← 伴随法灵敏度求解
├── simp/
│   └── simpmaterial.py     ← SIMP_BSPFieldMaterials
└── task_scripts/          ← 协同设计任务脚本目录（示例）
```

<a id="section-类继承链"></a>

### 7.2 类继承链

```
MaterialsParams                 ← 聚合多个材料接口并拼接设计变量
  ├── SIMP_BSPFieldMaterials    ← C3D4/C3D8 等实体 SIMP 密度场
  └── HomogeneousMaterial        ← C3D6 壳等单元的均匀材料

torchfea.elements.Element3DDefinition
  ├── add_material → torchfea.topology.WeightedMaterialDefinition
  └── add_energy   → torchfea.topology.FSkewPenaltyDefinition
```

<a id="section-数据流示意"></a>

### 7.3 数据流示意

```
Φ_G (CPGEO cps) ──→ modify_assembly() ──→ 壳层节点坐标
Φ_M (BSP cps)   ──→ set_materials()   ──→ μ(χ), κ(χ), p(χ)  @ 高斯点
                                         └─→ torchfea.topology
FEA 求解 ──→ 目标函数 ──→ 伴随法 ──→ dJ/dΦ_G + dJ/dΦ_M
                                        ├──→ UpdaterOffsetBoundaryPart
                                        └──→ UpdaterSIMPMaterial
```

---

<a id="section-关键实现细节"></a>

## 8 关键实现细节

<a id="section-几何偏置壳构建与计算图保持"></a>

### 8.1 几何：偏置壳构建与计算图保持

<a id="section-壳网格生成codesignoffset_boundary_partpy"></a>

#### 8.1.1 壳网格生成（`codesign/offset_boundary_part.py`）

`OffsetBoundaryPart._build_shell_c3d6()` 在每次重建网格时执行，以 CPGEO 分界面为起点向气腔侧偏置并构建 C3D6 楔形单元（内腔曲面索引从 1 开始）：

```python
from morphopt.optcore.mesh import mesh_controller

def _build_shell_c3d6(self, part: torchfea.part.PartDefinition) -> torchfea.part.PartDefinition:
    mesh = mesh_controller(part).initialize().get_part("mesh")
    # 获取 CPGEO 分界面上的三角网格（C3D4/C3D6 交界）
    tri_by_surface = {}
    for sidx in range(1, int(self.num_surface_interfaces)):
        surf_name = f"surface_{sidx}_All"
        tri = mesh.get_surface(surf_name).get_triangle_mesh().detach().cpu().numpy()
        tri_by_surface[sidx] = tri

    # 对每一层，沿法向反向（向气腔侧）偏移生成节点
    for layer in range(1, self.num_layers + 1):
        alpha = float(layer) / float(self.num_layers)
        new_xyz = base_nodes + alpha * disp
        nodes_all = torch.cat([nodes_all, new_xyz], dim=0)

    # 构建 C3D6 楔形单元连接
    wedge6 = np.stack([n0, n1, n2, n3, n4, n5], axis=1)
    part.parameters.nodes = nodes_all
    part.add_element(torchfea.elements.C3D6Definition(wedge6), "C3D6")

    # 创建偏移表面（用于气压加载）
    part.add_surface(
        torchfea.surface.SurfaceDefinition([("C3D6", elem_ids, 1)]), surf_name_offset
    )
    return part
```

<a id="section-解析法向量"></a>

#### 8.1.2 解析法向量

CPGEO 曲面的 `get_normals()` 直接返回指向 C3D4 侧（外侧）的参数化法向量（曲面从所属 Part 接口的 `surface_interfaces()` 取）：

```python
def _compute_normals(self, base_nodes):
    normal_list = []
    for sfidx in range(1, self.num_surface_interfaces):
        normals = self.surface_interfaces()[sfidx].get_normals(surf_node_uv)
        normal_list.append(normals)
    return torch.cat(normal_list, dim=0)
```

<a id="section-计算图保持"></a>

#### 8.1.3 计算图保持

每次梯度评估时，`modify_assembly()` 重建偏置节点坐标的计算图，使 autograd 能反向传播到控制点：

```python
def modify_assembly(self, design_sensitivity_vars, assembly):
    super().modify_assembly(design_sensitivity_vars, assembly)
    
    # 当前控制点 → 曲面节点 → 法向偏置目标 → 壳层节点
    # 整个链条通过 autograd 保持连接
    base_nodes = nodes[base_ids]
    target_nodes = self._compute_offset_targets(base_nodes)
    disp = target_nodes - base_nodes

    # 更新各层节点（计算图保留，用于后续灵敏度反传）
    for layer in range(1, self.num_layers + 1):
        alpha = float(layer) / float(self.num_layers)
        nodes[layer_ids] = base_nodes + alpha * disp
```

<a id="section-偏置层网格检查"></a>

#### 8.1.4 偏置层网格检查

```python
weights = shell.gaussian_weight
if not torch.isfinite(weights).all() or (weights <= 0).any():
    raise ValueError("Invalid offset shell mesh.")
```

---

<a id="section-材料bsp-场--ramp--自适应惩罚"></a>

### 8.2 材料：BSP 场 + RAMP + 自适应惩罚

<a id="section-bsp-场初始化"></a>

#### 8.2.1 BSP 场初始化

```python
# 初始化 BSP 场
basis_x = bspmap.BasisClamped(num_cps=nx, degree=degree)
basis_y = bspmap.BasisClamped(num_cps=ny, degree=degree)
basis_z = bspmap.BasisClamped(num_cps=nz, degree=degree)

bsp = bspmap.BSP(basis=[basis_x, basis_y, basis_z], control_points=control_points)
self.simp_field = bsp
self._cps = torch.from_numpy(bsp.control_points)  # 设计变量
```

<a id="section-ramp-密度插值"></a>

#### 8.2.2 RAMP 密度插值

```python
def get_material_ratio(self, designfield):
    rho = 1 / (1 + torch.exp(-designfield))          # Sigmoid → (0, 1)
    rho_penalty = RAMP_interpolation(rho, p=8)       # RAMP 惩罚
    ratio = rho_penalty * (1 - self._simp_ratio_min) + self._simp_ratio_min
    return ratio

def RAMP_interpolation(rho, p):
    return rho / (1 + p * (1 - rho))
```

<a id="section-空间导数代理计算图补全"></a>

#### 8.2.3 空间导数代理（计算图补全）

高斯点位置随几何控制点 $\mathbf{\Phi}_G$ 变化，但标准 BSP 查询将其视为常数，截断了 $\chi$ 对 $\mathbf{\Phi}_G$ 的梯度路径。此修正通过一阶泰勒展开补充该缺失链路：

```python
def get_ratio_with_spatial_derivative(self, nodes):
    # 计算设计场值及其空间梯度
    rdx = (wdx * cps).sum(dim=-1)   # ∂χ/∂x
    rdy = (wdy * cps).sum(dim=-1)   # ∂χ/∂y
    rdz = (wdz * cps).sum(dim=-1)   # ∂χ/∂z
    
    # 构造空间代理修正：Δχ ≈ ∇χ · Δx
    # surrogate 的值参与前向计算，但其梯度被 detach 阻断，
    # 只保留位置变化 Δx 对结果的梯度路径
    surrogate = rdx * x + rdy * y + rdz * z
    result = result + (surrogate - surrogate.detach())
    return result
```

表达式 `result + (surrogate - surrogate.detach())` 保持前向计算结果，同时在自动微分图中保留高斯点坐标至 $\chi$ 的梯度路径。该路径对应 $\partial\mathcal{J}/\partial\mathbf{\Phi}_G$ 中经材料场传递的贡献。

<a id="section-自适应惩罚因子-1"></a>

#### 8.2.4 自适应惩罚因子

```python
def get_penalty_factor(self, designfield):
    influence_max = -5          # χ ≥ -5  → 实体区，p ≈ 0
    influence_min = -6          # χ ≤ -6  → void 区，p ≈ p₀

    normalized = (influence_max - designfield) / (influence_max - influence_min)
    normalized = torch.clamp(normalized, 0.0, 1.0)

    # Smoothstep: C¹ 连续，-6→-5 区间内 0→1 光滑过渡
    penalty_factor = 6 * normalized**5 - 15 * normalized**4 + 10 * normalized**3
    return penalty_factor
```

<a id="section-材料装配"></a>

#### 8.2.5 材料装配

```python
# 以下片段假设已取得单元块 block 和对应的高斯点密度场 field。
block.delete_material()
block.add_material(
    torchfea.topology.WeightedMaterialDefinition(
        MaterialModels.create_material(self.material_parameters),
        torchfea.topology.WeightedMaterialParameters(self.get_material_ratio(field)),
    ),
    "matrix",
)
if self.if_use_simppenalty:
    block.add_energy(
        torchfea.topology.FSkewPenaltyDefinition(
            torchfea.topology.FSkewPenaltyParameters(self.get_penalty_factor(field) * self.voidpenalfactor)
        ),
        "void",
    )
```

<a id="section-壳材料处理独立材料接口"></a>

#### 8.2.6 壳材料处理（独立材料接口）

```python
class MaterialsParams(morphopt.MaterialsParams):
    def define_interface(self):
        self.add_interface(
            morphopt.SIMP_BSPFieldMaterials(
                material_parameters=self.materialmodels.NeoHookeanLnJParams(
                    mu=4.5, kappa=45.0),
                mumax=4.5, kappamax=45.0, simp_ratio_min=1e-4,
                bounding_box=[-10, 10, -10, 10, 0, 100],
                simp_field_resolution=1.0, degree=3,
                part_name="body", elementname="C3D4"),
            name="solid")
        self.add_interface(
            self.HomogeneousMaterial(
                material_parameters=self.materialmodels.NeoHookeanLnJParams(
                    mu=0.48, kappa=4.8),
                density=1.08e-9,
                part_name="body", elementname="C3D6"),
            name="shell")
```

---

<a id="section-正则化fskew--fgrad--huhu_lulu-单元实现"></a>

### 8.3 正则化：Fskew / Fgrad / HuHu_LuLu 单元实现

<a id="section-fskew-正则化实现"></a>

#### 8.3.1 Fskew 正则化实现

以下伪代码说明 Fskew 能量及其导数的计算。实际装配通过 `torchfea.topology.FSkewPenaltyDefinition` 注册能量项，见 8.3.2。

```text
class SIMPElementFskew(Element3D):
    def initialize(self, *args, **kwargs):
        super().initialize(*args, **kwargs)

        self._dN2WP = torch.einsum('geija,ge->geija',
            self.shape_function_d2_gaussian,
            self.gaussian_weight * self.penalfactor)

        self._EmdUe_2 = torch.zeros([self.num_nodes_per_elem, 3,
                                      self.num_nodes_per_elem, 3,
                                      self._elems.shape[0]])
        for I0 in range(3):
            for i0 in range(3):
                for j0 in range(3):
                    # +4 项：δ_{IJ}δ_{ik}δ_{jl}
                    I, i, j, J, k, l = I0, i0, j0, I0, i0, j0
                    self._EmdUe_2[:, I, :, J, :] += \
                        torch.einsum('gea,geb->abe',
                            self._dN2WP[:, :, i, j, :],
                            self.shape_function_d2_gaussian[:, :, k, l, :]) * 4
                    # -4 项：δ_{Ii}δ_{Jk}δ_{jl}
                    I, i, j, J, k, l = I0, i0, j0, i0, I0, j0
                    self._EmdUe_2[:, I, :, J, :] -= \
                        torch.einsum('gea,geb->abe',
                            self._dN2WP[:, :, i, j, :],
                            self.shape_function_d2_gaussian[:, :, k, l, :]) * 4

    def potential_Energy(self, RGC, rotation_matrix=None):
        Ea = super().potential_Energy(RGC, rotation_matrix)

        Ugrad2 = torch.zeros([num_gauss, num_elems, 3, 3, 3])
        for i in range(self.num_nodes_per_elem):
            Ugrad2 += shape_func_d2[..., i] * U[elems[:, i]]

        Fskew = Ugrad2 - Ugrad2.transpose(2, 3)
        Er = torch.einsum('gIij,ge->', Fskew**2,
                          self.gaussian_weight * self.penalfactor)
        return Ea + Er

    def _get_EpdUe_EpdUe2(self, U, if_onlyforce=False):
        result0 = super()._get_EpdUe_EpdUe2(U, if_onlyforce)

        Ugrad2 = sum(shape_func_d2[i] * U[elems[:, i]]
                     for i in range(self.num_nodes_per_elem))
        EmdUgrad2 = 4 * (Ugrad2 - Ugrad2.transpose(2, 3))
        EmdUe = torch.einsum('gIij,geija->aIe', EmdUgrad2, self._dN2WP)

        if if_onlyforce:
            return EmdUe + result0
        return EmdUe + result0[0], self._EmdUe_2 + result0[1]
```

<a id="section-默认单元组合"></a>

#### 8.3.2 默认单元组合

```python
block = torchfea.elements.C3D10Definition(connectivity)
block.add_material(torchfea.topology.WeightedMaterialDefinition(
    matrix, torchfea.topology.WeightedMaterialParameters(ratio)
), "matrix")
block.add_energy(torchfea.topology.FSkewPenaltyDefinition(
    torchfea.topology.FSkewPenaltyParameters(penalty)
), "void")
```

---

<a id="section-灵敏度分析与自动微分"></a>

### 8.4 灵敏度分析与自动微分

<a id="section-设计变量到装配体的映射"></a>

#### 8.4.1 设计变量到装配体的映射

```python
# 几何控制点 → 修改节点坐标
geometry.modify_assembly(dv['geometry'], assembly)

# 材料密度控制点 → 修改高斯点材料属性
materials.modify_assembly(dv['materials'], assembly)
```

<a id="section-联合灵敏度求解"></a>

#### 8.4.2 联合灵敏度求解

单次 FEA 求解后，通过伴随法自动求导得到目标对所有设计变量的梯度：

```python
analyzer = torchfea.StaticSensitivityAnalyzer(self.fe.definition, list(self.fe_results.values()))
design_gradients = analyzer.get_jacobian_sensitivity(
    steps=list(self.fe_results),
    loads=self.jacobian_needed,
    design=torch.cat([Φ_G, Φ_M], dim=0),
    apply_design=apply_func,
    objective=self._adjoint_objective,
)
```

<a id="section-梯度分配"></a>

#### 8.4.3 梯度分配

```python
grad_G = design_gradients[:len(Φ_G)]  # → UpdaterBoundaryPart
grad_M = design_gradients[len(Φ_G):]  # → UpdaterSIMPMaterial
```

<a id="section-材料灵敏度平滑"></a>

#### 8.4.4 材料灵敏度平滑

`Sensitivity` 类将梯度构造为材料子优化的线性代理目标：

```python
class Sensitivity(BaseObjective):
    def __call__(self, cps, *args, **kwargs):
        return ((cps - self._cp0) * self.sensitivity).sum()
```

`DensityFieldMinimize` 提供轻微正则化，推动密度场趋于零：

```python
class DensityFieldMinimize(BaseObjective):
    def __call__(self, cps, *args, **kwargs):
        return self.scale * (cps.sum() + 1)**2
```

---

<a id="section-数值流程"></a>

## 9 数值流程

<a id="section-完整优化循环"></a>

### 9.1 完整优化循环

```
算法：Co-Design 协同优化
———————————————————————————————————
while 未收敛:
    # ---- 网格生成 ----
    1. 球面映射气腔（CPGEO）← Φ_G
    2. 生成 C3D4 四面体网格（实体域）
    3. 偏置壳构建（C3D6）← 气腔表面 + 厚度
    4. 创建偏移表面（气压加载面）
    
    # ---- 材料分配 ----
    5. BSP 场查询设计场 φ(x) ← Φ_M
    6. Sigmoid → RAMP(p=8) 惩罚插值：μ(φ), κ(φ)
    7. Smoothstep 映射 → 逐高斯点惩罚因子 p(φ)
    8. 壳单元分配均匀材料
    
    # ---- FEA ----
    9. Newton-Raphson 求解静力平衡
    
    # ---- 灵敏度 ----
    10. 目标函数计算
    11. 自动微分 + 伴随法 → dJ/dΦ_G, dJ/dΦ_M
    
    # ---- 几何子优化（UpdaterBoundaryPart） ----
    12. 形状导数代理目标 + 几何约束罚项
    13. L-BFGS 子优化 ← dJ/dΦ_G
    14. 更新 Φ_G（气腔控制点）
    
    # ---- 材料子优化（UpdaterSIMPMaterial） ----
    15. 材料灵敏度代理目标 + 密度范围约束
    16. L-BFGS 子优化 ← dJ/dΦ_M
    17. 更新 Φ_M（密度场控制点）
    
    # ---- 曲面重建 ----
    18. 若达到重建间隔，执行球面映射重建
    
    # ---- 保存 ----
    19. 保存历史、可视化
———————————————————————————————————
```

<a id="section-代码架构对应"></a>

### 9.2 代码架构对应

```
Controller                         → 优化主循环 (optcore/controller.py)
├── Params                         → 参数组合 (optcore/modelparams/params.py)
│   ├── Geometry (OffsetBoundaryPart) → 气腔 CPGEO + 偏置壳 (codesign/offset_boundary_part.py)
│   │   └── _build_shell_c3d6()    → C3D6 壳生成
│   │   └── modify_assembly()      → 更新节点坐标
│   ├── FEAParams (FEAParams) → FEA 参数 (optcore/modelparams/feaparams.py)
│   │   └── create_fea()           → 通用载荷和约束组装
│   └── MaterialsParams → solid SIMP + shell HomogeneousMaterial interfaces
│       ├── torchfea.topology      → WeightedMaterialDefinition + FSkewPenaltyDefinition
│       ├── get_material_ratio()    → Sigmoid + RAMP(p=8) 密度插值
│       ├── get_penalty_factor()    → Smoothstep 逐高斯点惩罚系数
│       └── set_materials()         → 分配 μ(φ), κ(φ) + penalfactor
├── Solver                    → FEA 求解 (optcore/solver.py)
├── ObjectiveFunction              → 目标函数 (由示例定义)
└── Updaters                       → 设计变量更新 (optcore/updaters/updaters.py)
    ├── UpdaterOffsetBoundaryPart    → 几何子优化
    │   ├── ShapeDerivative         → 形状灵敏度代理
    │   ├── Fairness / Distance    → 几何约束
    │   ├── InwardCurvatureRadius   → 内凹曲率约束 (codesign/constraints.py)
    │   ├── OffsetSurfaceMinThickness → 偏移面距离约束 (codesign/constraints.py)
    │   └── Cylinder               → 边界约束
    └── UpdaterSIMPMaterial           → 材料子优化
        ├── Sensitivity             → 材料灵敏度代理
        ├── DensityFieldMinimize    → 密度正则化
        └── MinValue / MaxValue    → 密度范围约束
```

<a id="section-设计变量数量参考"></a>

### 9.3 设计变量数量参考

以下为扭转协同设计算例的变量规模：

| 变量 | 数量 | 描述 |
|-----|------|------|
| 气腔控制点 $\mathbf{\Phi}_G$ | 477 × 3 = 1,431 | 球面映射 CPGEO |
| 密度场控制点 $\mathbf{\Phi}_M$ | 51 × 51 × 51 = 132,651 | 3 阶 BSP 场 |

两类变量数量差异悬殊，因此分别执行子优化可以针对各自特点设置不同的步长和收敛条件。

---

<a id="section-完整代码示例"></a>

## 10 完整代码示例

<a id="section-示例脚本结构"></a>

### 10.1 示例脚本结构

以下代码说明协同优化任务的模块定义：

```python
import morphopt
import torch
import cpgeo

# 材料参数
mumax = 4.82          # 最大剪切模量（硬材料）
minratio = 1e-6       # 最小密度比

class ThisController(morphopt.Controller):

    # ---- 目标函数 ----
    class ObjectiveFunction(morphopt.ObjectiveFunction):
        def objective_function(self):
            # 两个载荷步的势能差（扭转能量）
            E0 = assembly._total_Potential_Energy(RGC=RGC0)
            E1 = assembly._total_Potential_Energy(RGC=RGC1)
            return E1 - E0

    # ---- 参数定义 ----
    class Params(morphopt.Params):
        class GeometryParams(morphopt.GeometryParams):
            def define_interface(self):
                # 一个边界 Part：内腔曲面带偏置壳
                body = morphopt.OffsetBoundaryPart(
                    fea_seed_size=2.5,
                    shell_thickness=2.5,   # 壳厚度 2.5mm
                    num_layers=1)          # 单层壳
                body.add_surface_interface(body.BSP.initialize_cylinder(...))
                cavity = body.CPGEO.initialize_Sphere(...)
                cavity.is_updatable = True
                body.add_surface_interface(cavity)
                self.add_interface(body, name='body')

        class FEAParams(morphopt.FEAParams):
            def define_interface(self):
                self.add_interface(self.Pressure(
                    instance_name='body',
                    surface_name='surface_1_offset'),  # 气压加载在偏移面
                    name='pressure_1')

        class MaterialsParams(morphopt.MaterialsParams):
            def define_interface(self):
                self.add_interface(morphopt.SIMP_BSPFieldMaterials(
                    material_parameters=self.materialmodels.NeoHookeanLnJParams(
                        mu=mumax, kappa=mumax * 10),
                    mumax=mumax, kappamax=mumax * 10,
                    simp_ratio_min=minratio,
                    bounding_box=[-25, 25, -25, 25, 0, 50],
                    simp_field_resolution=1.0, degree=3,
                    voidpenalfactor=1e-1,
                    part_name="body", elementname="C3D4"),
                    name="solid")
                self.add_interface(self.HomogeneousMaterial(
                    material_parameters=self.materialmodels.NeoHookeanLnJParams(
                        mu=0.48, kappa=4.8),
                    density=1.08e-9,
                    part_name="body", elementname="C3D6"),
                    name="shell")

    # ---- 更新器 ----
    class Updater(morphopt.Updaters):
        def define_updater(self) -> None:
            # name 指定目标接口：绑定 params.geometry 中名称为 body 的 Part
            self.add_geometry_updater(self.UpdaterOffsetBoundaryPart(), name='body')
            # 从 params.materials 里找名为 solid 的材料接口
            self.add_material_updater(self.UpdaterSIMPMaterial(), name='solid')

        def __init__(self, params):
            super().__init__(params=params)

        class UpdaterOffsetBoundaryPart(morphopt.UpdaterOffsetBoundaryPart):
            def __init__(self):
                super().__init__(max_step_iter=100)   # 不带目标

            def define_objective(self) -> None:
                self.add_objective_function(self.objectivefuncs.ShapeDerivative())
                # 约束只作用于本更新器绑定的 Part
                self.add_constraints(self.objectivefuncs.Fairness())
                self.add_constraints(self.objectivefuncs.Distance(min_distance=...))
                self.add_constraints(self.objectivefuncs.InwardCurvatureRadius())
                self.add_constraints(self.objectivefuncs.OffsetSurfaceMinThickness(min_distance=2.0))

        class UpdaterSIMPMaterial(morphopt.UpdaterSIMPMaterial):
            def __init__(self):
                super().__init__(max_step_iter=200, max_step_length=0.1)

            def define_objective(self) -> None:
                self.add_objective_function(Sensitivity())
                self.add_constraints(MinValue(xmin=0.001))
                self.add_constraints(MaxValue(xmax=0.999))
                self.if_update = True

if __name__ == '__main__':
    morphopt.start_optimization(device='cpu', restart_per_iteration=20)
```

<a id="section-其他-codesign-示例"></a>

### 10.2 其他 codesign 示例

协同优化可采用以下目标配置：

| 算例类型 | 目标 | 特点 |
|---------|------|------|
| 扭转角优化 | 最大化扭转角 | 3 重旋转对称气腔 + SIMP 骨架 |
| 扭转能量优化 | 最大化扭转释放能量 | 目标为势能差 |
| 伸长刚度优化 | 最大化伸长刚度 | 单向拉伸 |
| 收缩能量优化 | 最大化收缩能量 | 负泊松比效应 |
| 正收缩变形优化 | 正收缩变形 | 对比验证 |

---

<a id="section-参考文献"></a>

## 11 参考文献

1. **Chen F, Song Z, et al.** *Morphological Design for Pneumatic Soft Actuators and Robots with Desired Deformation Behavior.* IEEE Transactions on Robotics, 2023.

2. **Song Z, Chen F, et al.** *Continuum Jacobian based Computational Morphogenesis for Soft Robotic Workspace Optimization.* IEEE Transactions on Robotics, 2025.
