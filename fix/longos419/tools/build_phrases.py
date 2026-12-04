#!/usr/bin/env python3
"""O34: generate src/phrases.h — the IME phrase table.

Each entry: (toneless pinyin, word). Pinyin uses 'v' for u-umlaut,
matching pinyin_dict.h. Entries are sorted by pinyin for binary
search; ties keep list order (which is rough frequency order).
A word's codepoints come straight from Python's ord(), and the
editor renders them through the same codepoint->GB2312 path as
single-char candidates (GB2312 coverage: common words only —
anything outside GB2312 would not render, so this list sticks to
everyday vocabulary).
"""
import sys

WORDS = [
    # pronouns / people / family
    ("women", "我们"), ("nimen", "你们"), ("tamen", "他们"), ("ziji", "自己"),
    ("pengyou", "朋友"), ("xiansheng", "先生"), ("xiaojie", "小姐"), ("laoshi", "老师"),
    ("xuesheng", "学生"), ("tongxue", "同学"), ("haizi", "孩子"), ("fumu", "父母"),
    ("baba", "爸爸"), ("mama", "妈妈"), ("gege", "哥哥"), ("jiejie", "姐姐"),
    ("didi", "弟弟"), ("meimei", "妹妹"), ("jia", "家"), ("jiali", "家里"),
    ("jiaren", "家人"), ("dajia", "大家"), ("renmen", "人们"),
    # time
    ("xianzai", "现在"), ("jintian", "今天"), ("mingtian", "明天"), ("zuotian", "昨天"),
    ("shangwu", "上午"), ("zhongwu", "中午"), ("xiawu", "下午"), ("wanshang", "晚上"),
    ("zaoshang", "早上"), ("shijian", "时间"), ("shihou", "时候"), ("yihou", "以后"),
    ("yiqian", "以前"), ("xianzai", "现在"), ("gangcai", "刚才"), ("maodun", "矛盾"),
    ("meitian", "每天"), ("jinian", "今年"), ("qunian", "去年"), ("mingnian", "明年"),
    ("xingqi", "星期"), ("xingqiyi", "星期一"), ("xingqier", "星期二"), ("xingqisan", "星期三"),
    ("xingqisi", "星期四"), ("xingqiwu", "星期五"), ("xingqiliu", "星期六"), ("xingqitian", "星期天"),
    ("yue", "月"), ("xiaoshi", "小时"), ("fenzhong", "分钟"), ("xian", "先"),
    # place / direction
    ("zhongguo", "中国"), ("beijing", "北京"), ("shanghai", "上海"), ("xuexiao", "学校"),
    ("yiyuan", "医院"), ("shangdian", "商店"), ("fandian", "饭店"), ("jichang", "机场"),
    ("chezhan", "车站"), ("gongyuan", "公园"), ("tushuguan", "图书馆"), ("dianyingyuan", "电影院"),
    ("chaoshi", "超市"), ("yinhang", "银行"), ("gongsi", "公司"), ("bangongshi", "办公室"),
    ("jiaoshi", "教室"), ("sushe", "宿舍"), ("canguan", "餐馆"),
    ("zheli", "这里"), ("nali", "那里"), ("nali", "哪里"), ("shangmian", "上面"),
    ("xiamian", "下面"), ("limian", "里面"), ("waimian", "外面"), ("zuobian", "左边"),
    ("youbian", "右边"), ("qianmian", "前面"), ("houmian", "后面"), ("pangbian", "旁边"),
    ("duimian", "对面"), ("zhongjian", "中间"), ("fujin", "附近"), ("yuan", "远"),
    ("chengshi", "城市"), ("nongcun", "农村"), ("difang", "地方"), ("lu", "路"),
    ("dalu", "大路"), ("jiaotong", "交通"),
    # common nouns
    ("shouji", "手机"), ("diannao", "电脑"), ("dianhua", "电话"), ("dianshi", "电视"),
    ("dianying", "电影"), ("yinyue", "音乐"), ("shu", "书"), ("baozhi", "报纸"),
    ("zidian", "字典"), ("zuoye", "作业"), ("kaoshi", "考试"), ("wenti", "问题"),
    ("dapian", "大片"), ("dongxi", "东西"), ("yifu", "衣服"), ("xiezi", "鞋子"),
    ("maozi", "帽子"), ("yanjing", "眼镜"), ("shui", "水"), ("cha", "茶"),
    ("kafei", "咖啡"), ("pijiu", "啤酒"), ("mifan", "米饭"), ("miantiao", "面条"),
    ("jidan", "鸡蛋"), ("niunai", "牛奶"), ("mianbao", "面包"), ("pingguo", "苹果"),
    ("xiangjiao", "香蕉"), ("xigua", "西瓜"), ("putao", "葡萄"), ("caomei", "草莓"),
    ("shuiguo", "水果"), ("shucai", "蔬菜"), ("rou", "肉"), ("yu", "鱼"),
    ("tang", "糖"), ("yan", "盐"), ("qian", "钱"), ("piao", "票"),
    ("chepiao", "车票"), ("menpiao", "门票"), ("feijipiao", "飞机票"), ("huoche", "火车"),
    ("feiji", "飞机"), ("qiche", "汽车"), ("gonggongqiche", "公共汽车"), ("chuzuche", "出租车"),
    ("zixingche", "自行车"), ("chuan", "船"), ("ditie", "地铁"), ("men", "门"),
    ("chuang", "床"), ("zhuozi", "桌子"), ("yizi", "椅子"), ("deng", "灯"),
    ("yaoshi", "钥匙"), ("yusan", "雨伞"), ("bao", "包"), ("bi", "笔"),
    ("zhi", "纸"), ("hua", "花"), ("shu", "树"), ("cao", "草"),
    ("tianqi", "天气"), ("taiyang", "太阳"), ("yueliang", "月亮"), ("xingxing", "星星"),
    ("yu", "雨"), ("xue", "雪"), ("feng", "风"), ("yun", "云"),
    ("hai", "海"), ("he", "河"), ("hu", "湖"), ("shan", "山"),
    ("mao", "猫"), ("gou", "狗"), ("niao", "鸟"), ("ma", "马"),
    ("niu", "牛"), ("yang", "羊"), ("zhu", "猪"), ("tuzi", "兔子"),
    ("shenti", "身体"), ("tou", "头"), ("yanjing", "眼睛"), ("erduo", "耳朵"),
    ("bizi", "鼻子"), ("zui", "嘴"), ("shou", "手"), ("jiao", "脚"),
    ("xin", "心"), ("yisheng", "医生"), ("hushi", "护士"), ("bingren", "病人"),
    ("yao", "药"),
    # verbs / everyday actions
    ("xihuan", "喜欢"), ("zhidao", "知道"), ("juede", "觉得"), ("xiang", "想"),
    ("renwei", "认为"), ("xiwang", "希望"), ("keyi", "可以"), ("yinggai", "应该"),
    ("keneng", "可能"), ("yiding", "一定"), ("bixu", "必须"), ("xuyao", "需要"),
    ("zhunbei", "准备"), ("kaishi", "开始"), ("jieshu", "结束"), ("jixu", "继续"),
    ("tingzhi", "停止"), ("bangzhu", "帮助"), ("xiexie", "谢谢"), ("duibuqi", "对不起"),
    ("meiguanxi", "没关系"), ("buyong", "不用"), ("buyongxie", "不用谢"), ("zaijian", "再见"),
    ("huanying", "欢迎"), ("qing", "请"), ("hao", "好"), ("chi", "吃"),
    ("he", "喝"), ("shui", "睡"), ("shuijiao", "睡觉"), ("qichuang", "起床"),
    ("shangxue", "上学"), ("shangban", "上班"), ("xiaban", "下班"), ("fangxue", "放学"),
    ("huijia", "回家"), ("chumen", "出门"), ("jinlai", "进来"), ("chulai", "出来"),
    ("shanglai", "上来"), ("xialai", "下来"), ("huilai", "回来"), ("guolai", "过来"),
    ("zoulu", "走路"), ("paobu", "跑步"), ("youyong", "游泳"), ("qiche", "骑车"),
    ("kaiche", "开车"), ("zuoche", "坐车"), ("mai", "买"), ("mai", "卖"),
    ("mai dongxi", "买东西"), ("huadian", "花店"), ("kandianying", "看电影"), ("kanshu", "看书"),
    ("kan dianshi", "看电视"), ("ting", "听"), ("tingyinyue", "听音乐"), ("shuo", "说"),
    ("shuohua", "说话"), ("jiang", "讲"), ("wen", "问"), ("huida", "回答"),
    ("jieshao", "介绍"), ("renshi", "认识"), ("jide", "记得"), ("wangji", "忘记"),
    ("gaosu", "告诉"), ("jiaoxue", "教学"), ("xuexi", "学习"), ("fuxi", "复习"),
    ("liuxing", "流行"), ("liuxue", "留学"), ("gongzuo", "工作"), ("shangke", "上课"),
    ("xiake", "下课"), ("kaikou", "开口"), ("xiezi", "写字"), ("du", "读"),
    ("dushu", "读书"), ("changge", "唱歌"), ("tiaowu", "跳舞"), ("wan", "玩"),
    ("da dianhua", "打电话"), ("fa duanxin", "发短信"), ("shangwang", "上网"), ("xiuxi", "休息"),
    ("yundong", "运动"), ("dalanshu", "打篮球"), ("ti zuqiu", "踢足球"), ("da pingpangqiu", "打乒乓球"),
    ("chifan", "吃饭"), ("zuofan", "做饭"), ("xizao", "洗澡"), ("xilian", "洗脸"),
    ("shuaya", "刷牙"), ("xiyifu", "洗衣服"), ("dasaoweisheng", "打扫卫生"), ("kaihui", "开会"),
    ("lvxing", "旅行"), ("lvyou", "旅游"), ("paizhao", "拍照"), ("zhao xiang", "照相"),
    ("gouwu", "购物"), ("songli", "送礼"), ("song", "送"), ("jie", "接"),
    ("jidian", "几点"), ("zenme", "怎么"), ("weishenme", "为什么"), ("shenme", "什么"),
    # adjectives / states
    ("gaoxing", "高兴"), ("kuaile", "快乐"), ("mang", "忙"), ("lei", "累"),
    ("jiao", "饺"), ("leng", "冷"), ("re", "热"), ("liangkuai", "凉快"),
    ("nuanhe", "暖和"), ("shufu", "舒服"), ("nanshou", "难受"), ("ekou", "饿"),
    ("ke", "渴"), ("bao", "饱"), ("jiankang", "健康"), ("piaoliang", "漂亮"),
    ("shuai", "帅"), ("congming", "聪明"), ("ben", "笨"), ("yonggan", "勇敢"),
    ("haipa", "害怕"), ("danxin", "担心"), ("fangxin", "放心"), ("xiao xin", "小心"),
    ("renao", "热闹"), ("anjing", "安静"), ("ganjing", "干净"), ("pianyi", "便宜"),
    ("gui", "贵"), ("kuai", "快"), ("man", "慢"), ("zao", "早"),
    ("wan", "晚"), ("chang", "长"), ("duan", "短"), ("gao", "高"),
    ("ai", "矮"), ("pang", "胖"), ("shou", "瘦"), ("zhong", "重"),
    ("qing", "轻"), ("yuan", "圆"), ("xin", "新"), ("jiu", "旧"),
    ("hao chi", "好吃"), ("hao he", "好喝"), ("hao kan", "好看"), ("hao ting", "好听"),
    ("youqu", "有趣"), ("yisi", "意思"), ("youyisi", "有意思"), ("meiyisi", "没意思"),
    ("zhongyao", "重要"), ("rongyi", "容易"), ("nan", "难"), ("jiandan", "简单"),
    ("fuza", "复杂"), ("zhengque", "正确"), ("cuowu", "错误"), ("yuan", "原"),
    # numbers / measure / common phrases
    ("yi", "一"), ("liang", "两"), ("duo", "多"), ("shao", "少"),
    ("yixie", "一些"), ("henduo", "很多"), ("tai", "太"), ("feichang", "非常"),
    ("tebie", "特别"), ("zhende", "真的"), ("dagai", "大概"), ("yigong", "一共"),
    ("yiqi", "一起"), ("yixia", "一下"), ("dian", "点"), ("kuaile", "快乐"),
    ("meiguanxi", "没关系"), ("buhao yisi", "不好意思"), ("dui bu qi", "对不起"),
    ("mei shenme", "没什么"), ("bu zhidao", "不知道"), ("ting bu dong", "听不懂"),
    ("kan bu dong", "看不懂"), ("mei banfa", "没办法"), ("zenme yang", "怎么样"),
    ("zenme ban", "怎么办"), ("duo shao", "多少"), ("duo shao qian", "多少钱"),
    ("ji dian", "几点"), ("jin tian", "今天"), ("mei you", "没有"),
    ("hai you", "还有"), ("jiu shi", "就是"), ("dan shi", "但是"),
    ("yin wei", "因为"), ("suo yi", "所以"), ("ru guo", "如果"), ("sui ran", "虽然"),
    ("hai shi", "还是"), ("huo zhe", "或者"), ("yi jing", "已经"), ("zheng zai", "正在"),
    ("ma shang", "马上"), ("yi hui", "一会"), ("yi bian", "一边"),
    ("zai shuo", "再说"), ("qi shi", "其实"), ("bi ru", "比如"),
    # work / study / tech
    ("kecheng", "课程"), ("hanyu", "汉语"), ("yingyu", "英语"), ("shuxue", "数学"),
    ("lishi", "历史"), ("dili", "地理"), ("wuli", "物理"), ("huaxue", "化学"),
    ("shengwu", "生物"), ("yuwen", "语文"), ("chengji", "成绩"), ("daxue", "大学"),
    ("zhongxue", "中学"), ("xiaoxue", "小学"), ("yanjiusheng", "研究生"), ("benke", "本科"),
    ("bisai", "比赛"), ("huodong", "活动"), ("jihua", "计划"), ("mubiao", "目标"),
    ("jingli", "经理"), ("laoban", "老板"), ("tongshi", "同事"), ("kehu", "客户"),
    ("huiyi", "会议"), ("baogao", "报告"), ("wenjian", "文件"), ("youjian", "邮件"),
    ("wangluo", "网络"), ("wangzhan", "网站"), ("ruanjian", "软件"), ("yingjian", "硬件"),
    ("pingmu", "屏幕"), ("jianpan", "键盘"), ("shubiao", "鼠标"), ("yinxiang", "音响"),
    ("xiangji", "相机"), ("weixin", "微信"), ("zhifubao", "支付宝"), ("taobao", "淘宝"),
    ("waimai", "外卖"), ("kuaidi", "快递"), ("didache", "打车"), ("gaotie", "高铁"),
    ("dongche", "动车"), ("huochezhan", "火车站"), ("feijichang", "飞机场"), ("lvyou", "旅游"),
    ("jingdian", "景点"), ("menpiao", "门票"), ("jiudian", "酒店"), ("minsu", "民宿"),
    # nature / life
    ("chuntian", "春天"), ("xiatian", "夏天"), ("qiutian", "秋天"), ("dongtian", "冬天"),
    ("jijie", "季节"), ("kongqi", "空气"), ("huanjing", "环境"), ("senlin", "森林"),
    ("caoyuan", "草原"), ("shamo", "沙漠"), ("haiyang", "海洋"), ("dao", "岛"),
    ("dongwu", "动物"), ("zhiwu", "植物"), ("xiongmao", "熊猫"), ("laohu", "老虎"),
    ("houzi", "猴子"), ("daxiang", "大象"), ("she", "蛇"), ("long", "龙"),
    ("zaofan", "早饭"), ("wufan", "午饭"), ("wanfan", "晚饭"), ("xiaochi", "小吃"),
    ("huoguo", "火锅"), ("jiaozi", "饺子"), ("baozi", "包子"), ("miantiao", "面条"),
    ("chaofan", "炒饭"), ("chaocai", "炒菜"), ("kaoya", "烤鸭"), ("beijing kaoya", "北京烤鸭"),
    ("hongse", "红色"), ("huangse", "黄色"), ("lanse", "蓝色"), ("lvse", "绿色"),
    ("baise", "白色"), ("heise", "黑色"), ("zise", "紫色"), ("fenhongse", "粉红色"),
    ("yanse", "颜色"), ("xihongshi", "西红柿"), ("tudou", "土豆"), ("huanggua", "黄瓜"),
    # social / abstract
    ("shehui", "社会"), ("guojia", "国家"), ("zhengfu", "政府"), ("jingji", "经济"),
    ("wenhua", "文化"), ("jiaoyu", "教育"), ("keji", "科技"), ("fazhan", "发展"),
    ("shijie", "世界"), ("lishi", "历史"), ("weilai", "未来"), ("xianzai", "现在"),
    ("guoqu", "过去"), ("shenghuo", "生活"), ("jiating", "家庭"), ("aiqing", "爱情"),
    ("youqing", "友情"), ("hun", "婚"), ("jiehun", "结婚"), ("lihun", "离婚"),
    ("shengri", "生日"), ("jieri", "节日"), ("chunjie", "春节"), ("zhongqiujie", "中秋节"),
    ("duanwujie", "端午节"), ("guoqingjie", "国庆节"), ("shengdanjie", "圣诞节"), ("xinnian", "新年"),
    ("liwu", "礼物"), ("hongbao", "红包"), ("nianhuo", "年货"), ("fangjia", "放假"),
    ("jiari", "假日"), ("shangxue", "上学"), ("nianji", "年级"), ("banji", "班级"),
    ("xiao zhang", "校长"), ("jiaoshi", "教室"), ("ticao", "体操"), ("zuo ticao", "做体操"),
]

def main():
    entries = []
    seen = set()
    for py, word in WORDS:
        py = py.replace(" ", "")
        if py in seen:
            continue
        seen.add(py)
        entries.append((py, word))
    entries.sort(key=lambda e: e[0])
    pys = []
    offs = []
    cps = []
    for py, word in entries:
        offs.append(len(pys))
        pys.extend(py.encode("ascii"))
        pys.append(0)
        for ch in word:
            cps.append(ord(ch))
    offs.append(len(pys))
    out = []
    out.append("/* phrases.h - generated by tools/build_phrases.py (O34).")
    out.append("   Phrase table for the pinyin IME: toneless pinyin (v = u-umlaut)")
    out.append("   -> 2..5 codepoints per entry, sorted by pinyin. */")
    out.append("#ifndef PHRASES_H")
    out.append("#define PHRASES_H")
    out.append("#include \"types.h\"")
    out.append("#define PH_N %d" % len(entries))
    out.append("static const char ph_py_str[] = {")
    for i in range(0, len(pys), 20):
        out.append("    " + ",".join(str(b) for b in pys[i:i + 20]) + ",")
    out.append("};")
    out.append("static const u32 ph_py_off[] = {")
    for i in range(0, len(offs), 12):
        out.append("    " + ",".join(str(v) for v in offs[i:i + 12]) + ",")
    out.append("};")
    out.append("static const u8 ph_word_len[] = {")
    lens = [len(w) for _, w in entries]
    for i in range(0, len(lens), 20):
        out.append("    " + ",".join(str(v) for v in lens[i:i + 20]) + ",")
    out.append("};")
    coffs = []
    acc = 0
    for _, w in entries:
        coffs.append(acc)
        acc += len(w)
    coffs.append(acc)
    out.append("static const u32 ph_cp_off[] = {")
    for i in range(0, len(coffs), 12):
        out.append("    " + ",".join(str(v) for v in coffs[i:i + 12]) + ",")
    out.append("};")
    out.append("static const u32 ph_cp[] = {")
    for i in range(0, len(cps), 12):
        out.append("    " + ",".join("0x%X" % v for v in cps[i:i + 12]) + ",")
    out.append("};")
    out.append("#endif")
    sys.stdout.write("\n".join(out) + "\n")
    print("// entries: %d, codepoints: %d" % (len(entries), len(cps)), file=sys.stderr)

if __name__ == "__main__":
    main()
