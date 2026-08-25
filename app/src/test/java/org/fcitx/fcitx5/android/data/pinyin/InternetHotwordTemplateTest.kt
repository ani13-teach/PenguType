/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
package org.fcitx.fcitx5.android.data.pinyin

import java.nio.ByteBuffer
import java.nio.charset.CodingErrorAction
import java.nio.charset.StandardCharsets
import java.nio.file.Files
import java.nio.file.Path
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Test

class InternetHotwordTemplateTest {

    private data class Entry(
        val key: String,
        val order: Int,
        val value: String,
    )

    private val entryPattern = Regex("""([A-Za-z]+),([1-9][0-9]*)=(.+)""")

    private val requiredAbbreviations = mapOf(
        "yyds" to "永远的神",
        "xswl" to "笑死我了",
        "awsl" to "啊我死了",
        "yysy" to "有一说一",
        "nsdd" to "你说得对",
        "zqsg" to "真情实感",
        "dbq" to "对不起",
        "dd" to "滴滴",
        "pyq" to "朋友圈",
        "plmm" to "漂亮妹妹",
        "plgg" to "漂亮哥哥",
    )

    private val approvedCandidates = listOf(
        // 近期网络热词
        "DeepSeek", "深度求索", "敬自己一杯", "助我破鼎", "基础不基础", "情绪价值",
        "如何呢又能怎", "村咖", "来财", "浪浪山小妖怪", "爱你老己", "活人感", "赛博对账",
        "情绪消费", "初代同事", "窝囊旅游", "反向旅游", "具身智能", "多巴胺排毒", "谷子经济",
        "预制人生", "韧性", "苏超",
        // 近年高频流行词
        "班味儿", "去班味儿", "松弛感", "主理人", "浓人", "淡人", "硬控", "水灵灵地",
        "小孩哥", "小孩姐", "显眼包", "电子榨菜", "脆皮年轻人", "多巴胺穿搭", "新中式",
        "搭子", "饭搭子", "旅游搭子", "学习搭子", "情绪稳定", "精神状态", "含金量还在上升",
        "City不City", "黑神话悟空", "偏偏你最争气",
        // 通用网络表达
        "破防了", "上头", "下头", "拿捏", "整活", "绝绝子", "离大谱", "太离谱了", "退退退",
        "我真的会谢", "大无语事件", "尊嘟假嘟", "泰裤辣", "栓Q", "芭比Q了", "你个老六",
        "神仙操作", "梦幻联动", "高能预警", "名场面", "名场面预定", "爷青回", "DNA动了",
        "狠狠共情", "代入感太强", "笑不活了", "笑发财了",
        // 职场与生活热词
        "打工人", "干饭人", "卷王", "内卷", "反内卷", "躺平", "摆烂", "摸鱼", "搬砖", "社恐",
        "社牛", "佛系", "精神内耗", "情绪内耗", "职场搭子", "同事搭子", "牛马", "牛马生活",
        "班味十足", "发疯文学", "没苦硬吃", "泼天富贵", "接住泼天富贵", "颗粒度对齐", "向上管理",
        "情绪价值拉满",
        // 社交平台常用词
        "吃瓜", "围观", "前排", "蹲后续", "蹲一个", "求链接", "求同款", "码住", "种草", "拔草",
        "避雷", "安利", "打卡", "晒图", "返图", "扩列", "互关", "回关", "私信", "已读不回", "秒回",
        "收藏吃灰", "一键三连", "点赞收藏", "关注走一波", "评论区见", "互联网嘴替",
        // 游戏与二次元用语
        "开黑", "组队", "上分", "带飞", "躺赢", "翻车", "开挂", "欧皇", "非酋", "氪金", "肝帝",
        "萌新", "大佬", "大神", "高玩", "满血复活", "残血反杀", "极限操作", "团灭", "破圈", "出圈",
        "谷子", "吃谷", "晒谷", "痛包", "痛车", "厨力", "梦女", "推し", "二创", "同人", "官配", "意难平",
        // 缩写映射
        "永远的神", "笑死我了", "啊我死了", "有一说一", "你说得对", "真情实感", "对不起", "滴滴",
        "朋友圈", "漂亮妹妹", "漂亮哥哥",
        // 低频长句
        "千百次练习只为这一刻", "从从容容游刃有余", "匆匆忙忙连滚带爬", "生活给我一巴掌",
        "年轻人有自己的生活方式", "不是不报时候未到", "这泼天的富贵终于轮到我了", "理想很丰满现实很骨感",
    )

    @Test
    fun templateIsUtf8NonEmptyAndEveryEntryHasLegalSyntax() {
        val text = readTemplate()
        val entries = parseEntries(text)

        assertFalse("The template must not be blank", text.isBlank())
        assertTrue("The template must contain at least one entry", entries.isNotEmpty())
        entries.forEach { entry ->
            assertTrue("Input code must contain ASCII letters: ${entry.key}", entry.key.matches(Regex("[A-Za-z]+")))
            assertTrue("Order must be positive: ${entry.order}", entry.order > 0)
            assertTrue("Candidate value must not be blank", entry.value.isNotBlank())
        }
    }

    @Test
    fun entryKeyAndValuePairsAreUnique() {
        val entries = parseEntries(readTemplate())
        val pairs = entries.map { it.key to it.value }

        assertEquals("The same input code and value must not be repeated", pairs.size, pairs.toSet().size)
    }

    @Test
    fun allApprovedCatalogCandidatesArePresent() {
        val values = parseEntries(readTemplate()).map { it.value }.toSet()
        val missing = approvedCandidates.filterNot(values::contains)

        assertTrue("Missing approved candidates: $missing", missing.isEmpty())
    }

    @Test
    fun requiredAbbreviationsMapExactly() {
        val entries = parseEntries(readTemplate())

        requiredAbbreviations.forEach { (key, expectedValue) ->
            assertEquals(
                "Abbreviation $key must map to exactly $expectedValue",
                listOf(expectedValue),
                entries.filter { it.key == key }.map { it.value },
            )
        }
    }

    @Test
    fun sameValueMayHaveDifferentInputCodes() {
        val entries = parseEntries(readTemplate())
        val aliases = entries.filter { it.value == "永远的神" }.map { it.key }

        assertEquals(setOf("yyds", "yongyuandeshen"), aliases.toSet())
        assertEquals(2, aliases.size)
    }

    private fun readTemplate(): String {
        val path = locateTemplate()
        if (!Files.isRegularFile(path)) {
            fail("Formal internet hotword asset is missing: $path")
        }
        val decoder = StandardCharsets.UTF_8.newDecoder()
            .onMalformedInput(CodingErrorAction.REPORT)
            .onUnmappableCharacter(CodingErrorAction.REPORT)
        return decoder.decode(ByteBuffer.wrap(Files.readAllBytes(path))).toString()
    }

    private fun parseEntries(text: String): List<Entry> =
        text.lineSequence().mapIndexedNotNull { index, rawLine ->
            val line = rawLine.trim()
            if (line.isEmpty() || line.startsWith('#') || line.startsWith(';')) {
                return@mapIndexedNotNull null
            }
            val match = entryPattern.matchEntire(line)
            if (match == null) {
                fail("Invalid customphrase syntax at line ${index + 1}: $rawLine")
                return@mapIndexedNotNull null
            }
            val value = match.groupValues[3]
            assertTrue("Candidate value must not be blank at line ${index + 1}", value.isNotBlank())
            Entry(
                key = match.groupValues[1],
                order = match.groupValues[2].toInt(),
                value = value,
            )
        }.toList()

    private fun locateTemplate(): Path {
        val relative = "usr/share/fcitx5/pinyin/internet-hotwords-customphrase"
        val start = Path.of(System.getProperty("user.dir") ?: ".").toAbsolutePath().normalize()
        val candidates = generateSequence(start) { it.parent }
            .flatMap { directory ->
                sequenceOf(
                    directory.resolve("app/src/main/assets/$relative"),
                    directory.resolve("src/main/assets/$relative"),
                )
            }
        return candidates.firstOrNull { Files.isRegularFile(it) }
            ?: start.resolve("app/src/main/assets/$relative")
    }
}
