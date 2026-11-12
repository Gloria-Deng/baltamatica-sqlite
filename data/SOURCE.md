# 数据来源凭据（Provenance Receipt）— `ghcn_wuhan_2019.csv`

本文件是本目录内 `ghcn_wuhan_2019.csv` 的取数凭据，用于说明该数据集**是真实观测值、来自可识别的官方源、以真实网络请求取得**，而非作者虚构或手工录入的示例。

---

## 1. 数据集与发布方

| 项目 | 内容 |
|---|---|
| 数据集名称 | Global Historical Climatology Network – Daily（GHCN-Daily / GHCNd），服务内数据集标识 `daily-summaries` |
| 发布 / 持有机构 | NOAA National Centers for Environmental Information（NCEI），U.S. Department of Commerce / NOAA / NESDIS |
| 取数时服务端数据集版本 | `3.34-upd-2026092518`（取自 `https://www.ncei.noaa.gov/pub/data/ghcn/daily/ghcnd-version.txt`；即 2026-09-25 18:00 UTC 起的增量更新，基线全量版本为 `3.34-por-2026091823`） |
| 官方元数据记录 | ISO 19115 记录 `gov.noaa.ncdc:C00861` |
| 下载者所在地 / 通道 | 中国大陆本机，HTTPS 直连 `www.ncei.noaa.gov`，无需鉴权、无 API key |

## 2. 台站标识

来自官方台站清单 `ghcnd-stations.txt`（第 33349 行，原样抄录）：

```
CHM00057494  30.6000  114.0500   34.0    WUHAN                                  57494
```

| 项目 | 内容 |
|---|---|
| GHCN-Daily 台站 ID | `CHM00057494`（11 字符：`CH` 中国 + `M000` + WMO 号 `57494`） |
| WMO 站号 | `57494` |
| 站名 | WUHAN（武汉） |
| 纬度 / 经度 | 30.6000 °N / 114.0500 °E |
| 海拔 | 34.0 m |

> **重要更正**：最初猜测的 ID `57494023999` 与 `USW00022063` **都不是武汉在 GHCN-Daily 中的 ID**。`57494023999` 在该库中不存在（见第 6 节实测），`USW00022063` 是美国站点编号格式。武汉的正确 ID 是 `CHM00057494`，系由官方 `ghcnd-stations.txt` 反查得到，不是推测。

## 3. 成功返回数据的请求 URL（逐字）

主取数 URL（本 CSV 即其响应体，未经任何改写）：

```
https://www.ncei.noaa.gov/access/services/data/v1?dataset=daily-summaries&stations=CHM00057494&startDate=2019-01-01&endDate=2019-12-31&dataTypes=TMAX,TMIN,TAVG,PRCP&format=csv&units=standard
```

返回 `HTTP 200`，响应头实测为：`Content-Type: text/csv;charset=utf-8`、`Content-Disposition: attachment; filename="daily-summaries-2026-09-26T17-16-22.csv"`、`Access-Control-Allow-Origin: *`、`Date: Sat, 26 Sep 2026 17:16:22 GMT`，13412 字节。

**可复现性已实测**：上述 URL 于 2026-09-26 17:06 UTC 与 17:16 UTC 各取一次，两次响应体 `cmp` 结果**逐字节相同**，SHA-256 均为第 7 节所列值。本目录文件即为该响应体原样落盘（`cp`，未重打任何一个数字、未改列序、未改行尾）。

用于交叉核对与元数据取证的辅助 URL（均返回 200）：

```
https://www.ncei.noaa.gov/pub/data/ghcn/daily/by_station/CHM00057494.csv.gz
https://www.ncei.noaa.gov/pub/data/ghcn/daily/ghcnd-stations.txt
https://www.ncei.noaa.gov/pub/data/ghcn/daily/readme.txt
https://www.ncei.noaa.gov/pub/data/ghcn/daily/readme-by_station.txt
https://www.ncei.noaa.gov/pub/data/ghcn/daily/ghcnd-version.txt
https://www.ncei.noaa.gov/metadata/geoportal/rest/metadata/item/gov.noaa.ncdc:C00861/html
```

## 4. 访问日期

- **UTC：2026-09-26**（服务端响应头 `Date: Sat, 26 Sep 2026 17:06:44 GMT`）
- 本机本地时间（UTC+8）：2026-09-27 01:07–01:11

## 5. 许可与使用条款（按来源自身措辞，未代为命名许可证）

**实测结论：NCEI 该数据集的官方元数据记录中并未标注任何 SPDX 式或具名许可证。** 在该记录全文里检索 `public domain`、`license`、`copyright`、`restrict` 等词，均为 0 命中。因此这里**不**声称它带某种名为 "CC0 / Public Domain Mark / BSD" 的许可证——那是编造。来源自身写下的条款原文如下：

- **Use Constraints（使用约束）**，原文首句：`Cite dataset when used as a source.` 并给出指定引用格式：
  > Menne, M.J., I. Durre, B. Korzeniewski, S. McNeill, K. Thomas, X. Yin, S. Anthony, R. Ray, R.S. Vose, B.E. Gleason, and T.G. Houston (2012): Global Historical Climatology Network - Daily (GHCN-Daily), Version 3. [indicate subset used]. NOAA National Climatic Data Center. doi:10.7289/V5D21VHZ [access date].
  >
  > 另要求同时引用：Menne, M.J., I. Durre, R.S. Vose, B.E. Gleason, and T.G. Houston, 2012: An Overview of the Global Historical Climatology Network-Daily Database. J. Atmos. Oceanic Technol., 29, 897-910. doi:10.1175/JTECH-D-11-00103.1.
- **Use liability / Access Constraints（责任声明）**，原文：`NOAA and NCEI cannot provide any warranty as to the accuracy, reliability, or completeness of furnished data. Users assume responsibility to determine the usability of these data.` 以及 `NOAA and NCEI make no warranty, expressed or implied, regarding these data, nor does the fact of distribution constitute such a warranty.`
- **Limitations（科学局限）**：记录中明确说明该库台站 originally 是为农业、水文、天气预报、航空等目的部署，并非按气候监测标准管理；GHCNd 逐日值未经均一化处理。

**据此对本仓库的实际含义**：来源施加的唯一实质条件是「**引用署名**」，未设再分发禁止条款；本目录已按上述格式在 `SOURCE.md` 中履行引用。至于「可安全随包再分发」这一判断，其法律依据是**美国联邦版权法 17 U.S.C. §105（美国政府作品在美国不享有版权）**——需注意这是**法典条文，不是 NCEI 页面上的原话**，本文件将两者分开标注，不混为一谈。

## 6. 试过的、未能取到数据的 URL（如实记录）

| 请求 | 结果 |
|---|---|
| `...data/v1?...stations=57494023999&...&dataTypes=TAVG,MAX,MIN,PRCP&...` | HTTP 200，但**仅表头、0 条数据行**（该站 ID 不存在于本库） |
| `...access/services/search/v1/data?dataset=daily-summaries&stations=57494023999...` | HTTP 200，`"count":0`、`"results":[]`，确认该 ID 无记录 |
| `https://www.ncei.noaa.gov/pub/data/ghcn/daily/by_station/57494023999.csv.gz` | **HTTP 404** |
| `.../by_station/57494999999.csv.gz` | **HTTP 404** |
| 主 URL 的 `dataTypes=TAVG,MAX,MIN` 组合 | HTTP 200，但 `MAX`/`MIN` 两列**全为空**；正确元素码为 `TMAX`/`TMIN`（已按此重取，见第 3 节） |
| `https://www.ncei.noaa.gov/pub/data/ghcn/daily/ghcnd-readme.txt` | HTTP 404（正确文件名是 `readme.txt`） |
| `https://www.ncei.noaa.gov/access/metadata/landing-page/bin/iso?id=gov.noaa.ncdc:C00862`（及 `isoXml` / `dataset_json` / `full_json`） | **HTTP 403 Forbidden**，改用 geoportal REST 通道成功 |
| `https://www.ncei.noaa.gov/disclaimer`、`.../data/global-historical-climate-network-daily/access/` | HTTP 404 |
| `https://registry.opendata.aws/ghcn-daily/` | HTTP 404（落到索引页） |
| `https://ghcnh.cma.cn/` | curl exit 6，DNS 无法解析（境内不可达），未采用 |

## 7. 落地文件的技术读数

| 项目 | 值 |
|---|---|
| 文件 | `data/ghcn_wuhan_2019.csv` |
| SHA-256 | `b936bb957bc9d6025accc8df4e693a3e28619341bcab84dcba85809e7ff06c2f` |
| 字节数 | **13412** |
| 行数 | 366（1 行表头 + **365 行数据**） |
| 编码 / 行尾 | ASCII，LF（`file` 判定 `CSV ASCII text`），字段全部带双引号 |
| 列（按响应原样顺序，未重排） | `STATION`, `DATE`, `PRCP`, `TAVG`, `TMAX`, `TMIN` |
| 日期覆盖 | `2019-01-01` … `2019-12-31`，365 天逐日一条、无重复、无缺日（2019 非闰年） |
| 台站列取值 | 全部为单一值 `CHM00057494` |

## 8. 数值范围与缺失值统计（用于合理性自检）

`units=standard` ⇒ **温度为华氏度 °F，降水为英寸 in**。这是来源服务自身的单位约定，非本包换算。

| 列 | 有值行数 | 空缺行数 | 最小 | 最大 | 换算为公制 |
|---|---|---|---|---|---|
| `TAVG` | **365 / 365（满）** | 0 | 31.0 °F | 95.0 °F | −0.6 °C … 35.0 °C |
| `TMAX` | 43 / 365 | 322 | 48.0 °F | 81.0 °F | 8.9 °C … 27.2 °C |
| `TMIN` | 51 / 365 | 314 | 27.0 °F | 80.0 °F | −1.7 °C … 26.7 °C |
| `PRCP` | 36 / 365 | 329 | 0.0 in | 0.7 in | 0 … 17.8 mm |

- **合理性**：武汉 1 月日均温最低 −0.6 °C、7–8 月日均温最高 35.0 °C，符合武汉「夏季火炉、冬季湿冷」的气候特征；降水日极值 17.8 mm 属中雨量级。**未出现 −9999 一类填充值。**
- **缺失值在本 CSV 中的表示方式：空字段（`""`）**，而**不是** `-9999`。4 个测量列 × 365 天 = 1460 个数据格，其中有值 495 格、空白 965 格；**0 行**四个测量列全空（每行至少有一个观测值，因 `TAVG` 满覆盖）。入库建表时若把空串直接转 `REAL` 会得到 NULL，这是正确行为，但**不要**再按 `-9999` 写过滤条件。
- **2019 年 `TMAX`/`TMIN` 覆盖稀疏是该站的真实情况，不是取数失败**（见第 10 节）。

## 9. 原始记录（`by_station`）侧的缩放约定与旗标 —— 交叉核对

`by_station/CHM00057494.csv.gz`（压缩 459937 字节）解压后为 **101896 条记录**、3511333 字节，覆盖该站全部观测期 `19510101`–`20250824`（字段：`ID,DATE,ELEMENT,DATA VALUE,M-FLAG,Q-FLAG,S-FLAG,OBS-TIME`，**无表头行**）。

- **缩放约定（源自 `readme.txt` 原文）**：`TAVG/TMAX/TMIN = tenths of degrees C`（°C × 10，整数）；`PRCP = tenths of mm`（mm × 10）；缺失值编码 `-9999`。
  例：`CHM00057494,20191229,TMAX,118,,,S,` ⇒ 11.8 °C ⇒ 53.24 °F ⇒ 服务侧给 `53`。✓
- **旗标实测（2019 年该站这 4 个元素全部记录）**：
  - `S-FLAG` 恒为 **`S`** = `Global Summary of the Day (NCDC DSI-9618)`，即经 WMO 全球电信系统交换的例行日报；
  - `Q-FLAG` **恒为空** = `did not fail any quality assurance check`（未触发任何质保检查失败）；
  - `M-FLAG`：`TAVG` 全部为 **`H`** = `represents highest or lowest hourly temperature (TMAX or TMIN) or the average of hourly values (TAVG)`，即该日均温是**由本站逐小时实测记录求平均得到**，不是插值或邻近站替代；`TMAX/TMIN/PRCP` 的 `M-FLAG` 为空。
- **两侧逐格对账结果**：把 `by_station` 原始整数按 °C×10→°F、mm×10→in 换算后与服务侧 CSV 比较——**495 个非空值全部一致（最大偏差 ≤ 0.5，即由 1 位小数取整造成的舍入）**；**965 个空格两侧完全对应**；**不对称 0 处**；**不匹配 0 处**。两个独立端点互为佐证。

## 10. 该站逐日要素的年度完整度（供选用年份时参考）

统计自 `by_station/CHM00057494.csv.gz` 的**非 −9999 真实记录条数**：

| 年份 | TMAX | TMIN | TAVG | PRCP |
|---|---|---|---|---|
| 2014 | 252 | 210 | 365 | 185 |
| 2015 | 60 | 208 | 365 | 194 |
| 2016 | 1 | 196 | 366 | 191 |
| 2017 | 2 | 98 | 365 | 120 |
| 2018 | 20 | 25 | 364 | 37 |
| **2019** | **43** | **51** | **365** | **36** |
| 2020 | 101 | 99 | 366 | 95 |
| 2021 | 176 | 169 | 363 | 230 |
| 2022 | 281 | 306 | 364 | 361 |
| 2023 | 277 | 295 | 365 | 363 |

即：2019 年只有 `TAVG` 是满覆盖。若插件演示更希望展示**逐日最高/最低温双序列或完整降水序列**，把 URL 中的 `startDate/endDate` 改为 **2022** 或 **2023** 即可用同一端点、同一台站取到 `TMAX≈280 天、TMIN≈300 天、PRCP≈360 天` 的 richer 序列；本包按任务指定沿用 2019 与 `ghcn_wuhan_2019.csv` 命名，未擅自改年份。

---

## 复跑命令

```bash
curl -sS -L --max-time 120 \
  "https://www.ncei.noaa.gov/access/services/data/v1?dataset=daily-summaries&stations=CHM00057494&startDate=2019-01-01&endDate=2019-12-31&dataTypes=TMAX,TMIN,TAVG,PRCP&format=csv&units=standard" \
  -o ghcn_wuhan_2019.csv
sha256sum ghcn_wuhan_2019.csv
# 期望：b936bb957bc9d6025accc8df4e693a3e28619341bcab84dcba85809e7ff06c2f  13412 bytes  366 lines
```

注意：NCEI 该端点响应体的**列顺序随 `dataTypes` 参数变化**，且数据集本身是**每日增量更新**的；若复跑时数据集版本号已前进，个别旗标或补录值理论上可能变化，届时请以新算得的 SHA-256 为准并更新本文件第 7 节。
