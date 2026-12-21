#include "Transliterator.h"
#include "TransliteratorData.h"
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <iterator>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Transliterator {
namespace {

std::vector<uint32_t> decodeUtf8(const std::string& s) {
    std::vector<uint32_t> cps;
    cps.reserve(s.size());
    const auto* b = reinterpret_cast<const uint8_t*>(s.data());
    size_t i = 0, n = s.size();
    while (i < n) {
        uint8_t c = b[i];
        if (c < 0x80) {
            cps.push_back(c);
            ++i;
        } else if ((c >> 5) == 0x6 && i + 1 < n && (b[i + 1] & 0xC0) == 0x80) {
            cps.push_back(((c & 0x1F) << 6) | (b[i + 1] & 0x3F));
            i += 2;
        } else if ((c >> 4) == 0xE && i + 2 < n && (b[i + 1] & 0xC0) == 0x80 && (b[i + 2] & 0xC0) == 0x80) {
            cps.push_back(((c & 0x0F) << 12) | ((b[i + 1] & 0x3F) << 6) | (b[i + 2] & 0x3F));
            i += 3;
        } else if ((c >> 3) == 0x1E && i + 3 < n && (b[i + 1] & 0xC0) == 0x80 && (b[i + 2] & 0xC0) == 0x80 && (b[i + 3] & 0xC0) == 0x80) {
            cps.push_back(((c & 0x07) << 18) | ((b[i + 1] & 0x3F) << 12) | ((b[i + 2] & 0x3F) << 6) | (b[i + 3] & 0x3F));
            i += 4;
        } else {
            ++i;
        }
    }
    return cps;
}

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out.push_back(char(cp));
    } else if (cp < 0x800) {
        out.push_back(char(0xC0 | (cp >> 6)));
        out.push_back(char(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(char(0xE0 | (cp >> 12)));
        out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(char(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(char(0xF0 | (cp >> 18)));
        out.push_back(char(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(char(0x80 | (cp & 0x3F)));
    }
}

bool isHiragana(uint32_t cp) { return cp >= 0x3040 && cp <= 0x309F; }
bool isKatakana(uint32_t cp) { return (cp >= 0x30A0 && cp <= 0x30FF) || (cp >= 0x31F0 && cp <= 0x31FF); }
bool isKana(uint32_t cp) { return isHiragana(cp) || isKatakana(cp); }
bool isCjk(uint32_t cp) { return (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0x3400 && cp <= 0x4DBF) || (cp >= 0xF900 && cp <= 0xFAFF); }
bool isHangul(uint32_t cp) { return (cp >= 0xAC00 && cp <= 0xD7AF) || (cp >= 0x1100 && cp <= 0x11FF) || (cp >= 0x3130 && cp <= 0x318F); }
bool isCyrillic(uint32_t cp) { return cp >= 0x0400 && cp <= 0x052F; }
bool isGreek(uint32_t cp) { return cp >= 0x0370 && cp <= 0x03FF; }
bool isArabic(uint32_t cp) { return cp >= 0x0600 && cp <= 0x06FF; }
bool isHebrew(uint32_t cp) { return cp >= 0x0590 && cp <= 0x05FF; }
bool isThai(uint32_t cp) { return cp >= 0x0E00 && cp <= 0x0E7F; }
bool isDevanagari(uint32_t cp) { return cp >= 0x0900 && cp <= 0x097F; }

bool isNonLatinCp(uint32_t cp) {
    return isKana(cp) || isCjk(cp) || isHangul(cp) || isCyrillic(cp) ||
           isGreek(cp) || isArabic(cp) || isHebrew(cp) || isThai(cp) || isDevanagari(cp);
}

// Chuyển Katakana cơ bản sang Hiragana để dùng chung 1 bảng chuyển đổi Kana -> Hepburn Romaji.
uint32_t kataToHira(uint32_t cp) {
    if (cp >= 0x30A1 && cp <= 0x30F6) return cp - 0x60;
    return cp;
}

const std::unordered_map<std::string, const char*>& kanaMap() {
    static const std::unordered_map<std::string, const char*> m = {
        // Digraphs (Hiragana)
        {"きゃ","kya"},{"きゅ","kyu"},{"きょ","kyo"},
        {"しゃ","sha"},{"しゅ","shu"},{"しょ","sho"},
        {"ちゃ","cha"},{"ちゅ","chu"},{"ちょ","cho"},
        {"にゃ","nya"},{"にゅ","nyu"},{"にょ","nyo"},
        {"ひゃ","hya"},{"ひゅ","hyu"},{"ひょ","hyo"},
        {"みゃ","mya"},{"みゅ","myu"},{"みょ","myo"},
        {"りゃ","rya"},{"りゅ","ryu"},{"りょ","ryo"},
        {"ぎゃ","gya"},{"ぎゅ","gyu"},{"ぎょ","gyo"},
        {"じゃ","ja"},{"じゅ","ju"},{"じょ","jo"},
        {"ぢゃ","ja"},{"ぢゅ","ju"},{"ぢょ","jo"},
        {"びゃ","bya"},{"びゅ","byu"},{"びょ","byo"},
        {"ぴゃ","pya"},{"ぴゅ","pyu"},{"ぴょ","pyo"},
        {"ふぁ","fa"},{"ふぃ","fi"},{"ふぇ","fe"},{"ふぉ","fo"},
        {"てぃ","ti"},{"でぃ","di"},{"とぅ","tu"},{"どぅ","du"},
        {"うぃ","wi"},{"うぇ","we"},{"うぉ","wo"},
        {"しぇ","she"},{"ちぇ","che"},{"じぇ","je"},
        {"つぁ","tsa"},{"つぃ","tsi"},{"つぇ","tse"},{"つぉ","tso"},
        {"ゔぁ","va"},{"ゔぃ","vi"},{"ゔ","vu"},{"ゔぇ","ve"},{"ゔぉ","vo"},
        // Monographs
        {"あ","a"},{"い","i"},{"う","u"},{"え","e"},{"お","o"},
        {"か","ka"},{"き","ki"},{"く","ku"},{"け","ke"},{"こ","ko"},
        {"さ","sa"},{"し","shi"},{"す","su"},{"せ","se"},{"そ","so"},
        {"た","ta"},{"ち","chi"},{"つ","tsu"},{"て","te"},{"と","to"},
        {"な","na"},{"に","ni"},{"ぬ","nu"},{"ね","ne"},{"の","no"},
        {"は","ha"},{"ひ","hi"},{"ふ","fu"},{"へ","he"},{"ほ","ho"},
        {"ま","ma"},{"み","mi"},{"む","mu"},{"め","me"},{"も","mo"},
        {"や","ya"},{"ゆ","yu"},{"よ","yo"},
        {"ら","ra"},{"り","ri"},{"る","ru"},{"れ","re"},{"ろ","ro"},
        {"わ","wa"},{"ゐ","wi"},{"ゑ","we"},{"を","wo"},{"ん","n"},
        {"が","ga"},{"ぎ","gi"},{"ぐ","gu"},{"げ","ge"},{"ご","go"},
        {"ざ","za"},{"じ","ji"},{"ず","zu"},{"ぜ","ze"},{"ぞ","zo"},
        {"だ","da"},{"ぢ","ji"},{"づ","zu"},{"で","de"},{"ど","do"},
        {"ば","ba"},{"び","bi"},{"ぶ","bu"},{"べ","be"},{"ぼ","bo"},
        {"ぱ","pa"},{"ぴ","pi"},{"ぷ","pu"},{"ぺ","pe"},{"ぽ","po"},
        {"ぁ","a"},{"ぃ","i"},{"ぅ","u"},{"ぇ","e"},{"ぉ","o"},
        {"ゃ","ya"},{"ゅ","yu"},{"ょ","yo"}
    };
    return m;
}

const std::vector<std::pair<std::string, const char*>>& jpCompounds() {
    static const std::vector<std::pair<std::string, const char*>> v = {
        // Cụm từ / động từ phổ biến trong lời bài hát Nhật
        {"運命","unmei"},{"さようなら","sayounara"},{"ありがとう","arigatou"},
        {"変わ","kawa"},{"変え","kae"},{"輝","kagaya"},{"永遠","eien"},{"奇跡","kiseki"},
        {"約束","yakusoku"},{"記憶","kioku"},{"時間","jikan"},{"世界","sekai"},
        {"未来","mirai"},{"過去","kako"},{"現在","ima"},{"希望","kibou"},{"絶望","zetsubou"},
        {"笑顔","egao"},{"言葉","kotoba"},{"気持ち","kimochi"},{"心","kokoro"},
        {"孤独","kodoku"},{"自由","jiyuu"},{"秘密","himitsu"},{"魔法","mahou"},
        {"星空","hoshizora"},{"夜空","yozora"},{"青空","aozora"},{"太陽","taiyou"},
        {"月明かり","tsukiakari"},{"流星","ryuusei"},{"季節","kisetsu"},{"桜","sakura"},
        {"今日","kyou"},{"明日","ashita"},{"昨日","kinou"},{"毎日","mainichi"},
        {"一人","hitori"},{"二人","futari"},{"一緒","issho"},{"全部","zenbu"},
        {"本当","hontou"},{"嘘","uso"},{"夢見","yumemi"},{"思い出","omoide"},
        {"忘","wasu"},{"覚","obo"},{"泣","na"},{"笑","wara"},{"愛し","aishi"},
        {"恋し","koishi"},{"信","shin"},{"願","nega"},{"祈","ino"},{"届","todo"},
        {"抱きしめ","dakishime"},{"守","mamo"},{"探","saga"},{"見つけ","mitsuke"},
        {"失","ushina"},{"消え","kie"},{"残","noko"},{"始ま","hajima"},{"終わ","owa"},
        {"続","tsudu"},{"歩","aru"},{"走","hashi"},{"飛","to"},{"歌","uta"},
        {"踊","odo"},{"眠","nemu"},{"目覚","meza"},{"聴","ki"},{"聞","ki"},
        {"見","mi"},{"言","i"},{"思","omo"},{"知","shi"},{"感","kan"},{"呼","yo"},
        {"待","ma"},{"会","a"},{"離","hana"},{"繋","tsuna"},{"触","fu"},
        {"壊","kowa"},{"傷","kizu"},{"痛","ita"},{"優し","yasashi"},{"強","tsuyo"},
        {"弱","yowa"},{"美し","utsukushi"},{"寂し","sabishi"},{"悲し","kanashi"},
        {"嬉し","ureshi"},{"楽し","tanoshi"},{"苦し","kurushi"},{"懐かし","natsukashi"},
        {"新し","atarashi"},{"古","furu"},{"白","shiro"},{"黒","kuro"},{"赤","aka"},
        {"青","ao"},{"蒼","ao"},{"紅","kurenai"},{"金","kin"},{"銀","gin"},
        {"光","hikari"},{"闇","yami"},{"影","kage"},{"炎","honoo"},{"氷","koori"},
        {"涙","namida"},{"瞳","hitomi"},{"胸","mune"},{"声","koe"},{"音","oto"},
        {"空","sora"},{"海","umi"},{"風","kaze"},{"雨","ame"},{"雪","yuki"},
        {"雲","kumo"},{"虹","niji"},{"花","hana"},{"星","hoshi"},{"月","tsuki"},
        {"夜","yoru"},{"朝","asa"},{"昼","hiru"},{"夕","yuu"},{"春","haru"},
        {"夏","natsu"},{"秋","aki"},{"冬","fuyu"},{"私","watashi"},{"僕","boku"},
        {"俺","ore"},{"君","kimi"},{"貴方","anata"},{"彼","kare"},{"彼女","kanojo"},
        {"誰","dare"},{"何","nani"},{"今","ima"},{"ここ","koko"},{"そこ","soko"},
        {"どこ","doko"},{"いつ","itsu"},{"なぜ","naze"},{"どう","dou"},{"人","hito"},
        {"愛","ai"},{"恋","koi"},{"夢","yume"},{"命","inochi"},{"魂","tamashii"},
        {"神","kami"},{"天","ten"},{"地","chi"},{"道","michi"},{"扉","tobira"},
        {"鍵","kagi"},{"翼","tsubasa"},{"羽","hane"},{"手","te"},{"足","ashi"},
        {"目","me"},{"耳","mimi"},{"口","kuchi"},{"顔","kao"},{"髪","kami"},
        {"背中","senaka"},{"指","yubi"},{"鼓動","kodou"},{"呼吸","kokyuu"},{"息","iki"},
        {"居","i"},{"行","i"},{"来","ki"},{"帰","kae"},{"出","de"},{"入","hai"},
        {"上","ue"},{"下","shita"},{"前","mae"},{"後","ato"},{"中","naka"},{"外","soto"},
        {"右","migi"},{"左","hidari"},{"遠","too"},{"近","chika"},{"高","taka"},
        {"深","fuka"},{"広","hiro"},{"長","naga"},{"短","mijika"},{"早","haya"},
        {"遅","oso"},{"多","oo"},{"少","suku"},{"大","oo"},{"小","chii"},
        {"真実","shinjitsu"},{"幻想","gensou"},{"運命","unmei"},{"瞬間","shunkan"},
        {"感情","kanjou"},{"理由","riyuu"},{"意味","imi"},{"答え","kotae"},
        {"名前","namae"},{"場所","basho"},{"世界","sekai"},{"物語","monogatari"},
        {"宝石","houseki"},{"時計","tokei"},{"鏡","kagami"},{"写真","shashin"},
        {"夜明け","yoake"},{"夕暮れ","yuugure"},{"黄昏","tasogare"},{"真夜中","mayonaka"},
        {"青春","seishun"},{"少年","shounen"},{"少女","shoujo"},{"大人","otona"},
        {"子供","kodomo"},{"友達","tomodachi"},{"仲間","nakama"},{"家族","kazoku"},
        {"恋人","koibito"},{"天使","tenshi"},{"悪魔","akuma"},{"神様","kamisama"},
        {"人間","ningen"},{"自分","jibun"},{"あなた","anata"},{"僕ら","bokura"},
        {"君ら","kimira"},{"私たち","watashitachi"},{"みんな","minna"},{"誰か","dareka"},
        {"何か","nanika"},{"どこか","dokoka"},{"いつか","itsuka"},{"すべて","subete"},
        {"最初","saisho"},{"最後","saigo"},{"始まり","hajimari"},{"終わり","owari"},
        {"途中","tochuu"},{"宇宙","uchuu"},{"地球","chikyuu"},{"世界中","sekaijuu"},
        {"電車","densha"},{"列車","ressha"},{"飛行機","hikouki"},{"季節","kisetsu"},
        {"青空","aozora"},{"流れ星","nagareboshi"},{"太陽","taiyou"},{"夕日","yuuhi"},
        {"朝日","asahi"},{"木漏れ日","komorebi"},{"蜃気楼","shinkirou"},{"残像","zanzou"},
        {"限界","genkai"},{"境界","kyoukai"},{"無限","mugen"},{"刹那","setsuna"},
        {"覚悟","kakugo"},{"決意","ketsui"},{"勇気","yuuki"},{"不安","fuan"},
        {"恐怖","kyoufu"},{"幸せ","shiawase"},{"温もり","nukumori"},{"悲しみ","kanashimi"},
        {"寂しさ","sabishisa"},{"優しさ","yasashisa"},{"強さ","tsuyosa"},{"弱さ","yowasa"},
        {"煌","kirame"},{"瞬","matata"},{"揺","yu"},{"震","furu"},
        {"燃","mo"},{"溶","to"},{"凍","koo"},{"咲","sa"},
        {"散","chi"},{"枯","ka"},{"溢","afu"},{"満","mi"},
        {"響","hibi"},{"奏","kana"},{"紡","tsumu"},{"描","ega"},
        {"刻","kiza"},{"映","utsu"},{"隠","kaku"},{"逃","ni"},
        {"追","o"},{"渡","wata"},{"越","ko"},{"超","ko"},
        {"進","susu"},{"戻","modo"},{"還","kae"},{"去","sa"},
        {"崩","kuzu"},{"落","o"},{"降","fu"},{"昇","nobo"},
        {"流","naga"},{"沈","shizu"},{"浮","u"},{"開","hira"},
        {"閉","to"},{"逢","a"},{"別","waka"},{"迎","muka"},
        {"送","oku"},{"唇","kuchibiru"},{"頬","hoo"},{"腕","ude"},
        {"肩","kata"},{"血","chi"},{"肌","hada"},{"街","machi"},
        {"町","machi"},{"駅","eki"},{"橋","hashi"},{"窓","mado"},
        {"部屋","heya"},{"壁","kabe"},{"花びら","hanabira"},{"翼","tsubasa"}
    };
    return v;
}

const std::unordered_map<uint32_t, const char*>& pinyinMap() {
    static const std::unordered_map<uint32_t, const char*> m = {
        {0x6211,"wo"},{0x4F60,"ni"},{0x4ED6,"ta"},{0x5979,"ta"},{0x7231,"ai"},{0x604B,"lian"},
        {0x5FC3,"xin"},{0x68A6,"meng"},{0x5929,"tian"},{0x7A7A,"kong"},{0x661F,"xing"},
        {0x6708,"yue"},{0x591C,"ye"},{0x98CE,"feng"},{0x96E8,"yu"},{0x96EA,"xue"},
        {0x82B1,"hua"},{0x6CEA,"lei"},{0x7B11,"xiao"},{0x54ED,"ku"},{0x4EBA,"ren"},
        {0x4E16,"shi"},{0x754C,"jie"},{0x65F6,"shi"},{0x95F4,"jian"},{0x5E74,"nian"},
        {0x65E5,"ri"},{0x4ECA,"jin"},{0x660E,"ming"},{0x6628,"zuo"},{0x662F,"shi"},
        {0x4E0D,"bu"},{0x6CA1,"mei"},{0x6709,"you"},{0x5728,"zai"},{0x7684,"de"},
        {0x4E86,"le"},{0x8FD8,"hai"},{0x90FD,"dou"},{0x5C31,"jiu"},{0x4F1A,"hui"},
        {0x80FD,"neng"},{0x60F3,"xiang"},{0x8981,"yao"},{0x53BB,"qu"},{0x6765,"lai"},
        {0x770B,"kan"},{0x542C,"ting"},{0x8BF4,"shuo"},{0x77E5,"zhi"},{0x9053,"dao"},
        {0x5FD8,"wang"},{0x8BB0,"ji"},{0x5F97,"de"},{0x505A,"zuo"},{0x7B49,"deng"},
        {0x7275,"qian"},{0x624B,"shou"},{0x773C,"yan"},{0x775B,"jing"},{0x58F0,"sheng"},
        {0x97F3,"yin"},{0x6B4C,"ge"},{0x5149,"guang"},{0x5F71,"ying"},{0x6D77,"hai"},
        {0x5C71,"shan"},{0x8DEF,"lu"},{0x5BB6,"jia"},{0x56DE,"hui"},{0x5F00,"kai"},
        {0x59CB,"shi"},{0x7ED3,"jie"},{0x675F,"shu"},{0x6C38,"yong"},{0x8FDC,"yuan"},
        {0x771F,"zhen"},{0x5047,"jia"},{0x597D,"hao"},{0x7F8E,"mei"},{0x5FEB,"kuai"},
        {0x4E50,"le"},{0x75DB,"tong"},{0x4F24,"shang"},{0x60B2,"bei"},{0x5B64,"gu"},
        {0x72EC,"du"},{0x4E00,"yi"},{0x4E8C,"er"},{0x4E09,"san"},{0x4E07,"wan"},
        {0x5343,"qian"},{0x767E,"bai"},{0x5341,"shi"},{0x591A,"duo"},{0x5C11,"shao"},
        {0x5927,"da"},{0x5C0F,"xiao"},{0x957F,"chang"},{0x77ED,"duan"},{0x9AD8,"gao"},
        {0x4F4E,"di"},{0x6DF1,"shen"},{0x6D45,"qian"},{0x767D,"bai"},{0x9ED1,"hei"},
        {0x7EA2,"hong"},{0x84DD,"lan"},{0x7D2B,"zi"},{0x91D1,"jin"},{0x795E,"shen"},
        {0x9B42,"hun"},{0x547D,"ming"},{0x8FD0,"yun"},{0x7F18,"yuan"},{0x5206,"fen"},
        {0x60C5,"qing"},{0x611F,"gan"},{0x89C9,"jue"},{0x5E78,"xing"},{0x798F,"fu"},
        {0x5E0C,"xi"},{0x671B,"wang"},{0x7B11,"xiao"},{0x8138,"lian"},{0x5634,"zui"},
        {0x62B1,"bao"},{0x5B88,"shou"},{0x627E,"zhao"},{0x5BFB,"xun"},{0x79BB,"li"},
        {0x522B,"bie"},{0x8D70,"zou"},{0x8DD1,"pao"},{0x98DE,"fei"},{0x9001,"song"},
        {0x7ED9,"gei"},{0x544A,"gao"},{0x8BC9,"su"},{0x95EE,"wen"},{0x7B54,"da"},
        {0x4EC0,"shen"},{0x4E48,"me"},{0x4E3A,"wei"},{0x56E0,"yin"},{0x6240,"suo"},
        {0x4EE5,"yi"},{0x5982,"ru"},{0x679C,"guo"},{0x4F46,"dan"},{0x5374,"que"},
        {0x53EA,"zhi"},{0x624D,"cai"},{0x66FE,"ceng"},{0x7ECF,"jing"},{0x603B,"zong"},
        {0x53C8,"you"},{0x518D,"zai"},{0x8FD9,"zhe"},{0x90A3,"na"},{0x8C01,"shei"},
        {0x54EA,"na"},{0x91CC,"li"},{0x5916,"wai"},{0x4E0A,"shang"},{0x4E0B,"xia"},
        {0x524D,"qian"},{0x540E,"hou"},{0x4E2D,"zhong"},{0x65C1,"pang"},{0x8FB9,"bian"},
        {0x670B,"peng"},{0x53CB,"you"},{0x548C,"he"},{0x8DDF,"gen"},{0x4E0E,"yu"},
        {0x7ED9,"gei"},{0x8BA9,"rang"},{0x628A,"ba"},{0x88AB,"bei"},{0x5BF9,"dui"},
        {0x9519,"cuo"},{0x65E0,"wu"},{0x6CD5,"fa"},{0x4E0D,"bu"},{0x613F,"yuan"},
        {0x610F,"yi"},{0x5FC3,"xin"},{0x601D,"si"},{0x5FF5,"nian"},{0x60F3,"xiang"},
        {0x76F8,"xiang"},{0x4FE1,"xin"},{0x9047,"yu"},{0x89C1,"jian"},{0x9519,"cuo"},
        {0x8FC7,"guo"},{0x8FD4,"fan"},{0x56DE,"hui"},{0x6D88,"xiao"},{0x5931,"shi"},
        {0x653E,"fang"},{0x5F03,"qi"},{0x575A,"jian"},{0x6301,"chi"},{0x52C7,"yong"},
        {0x6562,"gan"},{0x51B7,"leng"},{0x6696,"nuan"},{0x70ED,"re"},{0x706B,"huo"},
        {0x6C34,"shui"},{0x51B0,"bing"},{0x9633,"yang"},{0x6697,"an"},{0x5E7B,"huan"},
        {0x5F71,"ying"},{0x585E,"sai"},{0x751F,"sheng"},{0x6D3B,"huo"},{0x6B7B,"si"},
        {0x753B,"hua"},{0x9762,"mian"},{0x6625,"chun"},{0x590F,"xia"},{0x79CB,"qiu"},
        {0x51AC,"dong"},{0x65E9,"zao"},{0x665A,"wan"},{0x534A,"ban"},{0x5168,"quan"},
        {0x90E8,"bu"},{0x91CD,"zhong"},{0x65B0,"xin"},{0x65E7,"jiu"},{0x6E29,"wen"},
        {0x67D4,"rou"},{0x751C,"tian"},{0x82E6,"ku"},{0x9189,"zui"},{0x9192,"xing"},
        {0x7761,"shui"},{0x6DF1,"shen"},{0x51B2,"chong"},{0x52A8,"dong"},{0x9759,"jing"},
        {0x6162,"man"},{0x5FEB,"kuai"},{0x95EA,"shan"},{0x4EAE,"liang"},{0x6E05,"qing"},
        {0x695A,"chu"},{0x8F7B,"qing"},{0x629A,"fu"},{0x543B,"wen"},{0x62E5,"yong"},
        {0x5531,"chang"},{0x8DF3,"tiao"},{0x821E,"wu"},{0x8BD7,"shi"},{0x8BCD,"ci"},
        {0x66F2,"qu"},{0x8C03,"diao"},{0x54CD,"xiang"},{0x5F26,"xian"},{0x94C3,"ling"},
        {0x949F,"zhong"},{0x9F13,"gu"},{0x706F,"deng"},{0x70DB,"zhu"},{0x70DF,"yan"},
        {0x96FE,"wu"},{0x9732,"lu"},{0x971C,"shuang"},{0x96F7,"lei"},{0x7535,"dian"},
        {0x5F69,"cai"},{0x8679,"hong"},{0x9752,"qing"},{0x7EFF,"lv"},{0x9EC4,"huang"},
        {0x7070,"hui"},{0x6697,"an"},{0x5E7D,"you"},{0x5BC2,"ji"},{0x5BDE,"mo"},
        {0x6101,"chou"},{0x6068,"hen"},{0x6012,"nu"},{0x60CA,"jing"},{0x6015,"pa"},
        {0x604B,"lian"},{0x75F4,"chi"},{0x72C2,"kuang"},{0x9189,"zui"},{0x8FF7,"mi"},
        {0x7834,"po"},{0x788E,"sui"},{0x88C2,"lie"},{0x65AD,"duan"},{0x7EDD,"jue"},
        {0x7EED,"xu"},{0x7F20,"chan"},{0x7ED5,"rao"},{0x98D8,"piao"},{0x843D,"luo"},
        {0x964D,"jiang"},{0x5347,"sheng"},{0x8D77,"qi"},{0x4F0F,"fu"},{0x5012,"dao"},
        {0x7AD9,"zhan"},{0x5750,"zuo"},{0x8EBA,"tang"},{0x9760,"kao"},{0x4F9D,"yi"},
        {0x604B,"lian"},{0x76FC,"pan"},{0x671B,"wang"},{0x7B49,"deng"},{0x5019,"hou"},
        {0x5B88,"shou"},{0x62A4,"hu"},{0x6551,"jiu"},{0x5E2E,"bang"},{0x52A9,"zhu"}
    };
    return m;
}

std::string cpToUtf8(uint32_t cp) {
    std::string out;
    appendUtf8(out, cp);
    return out;
}

std::string hangulSyllableToRoman(uint32_t cp) {
    static const char* kInit[19] = {
        "g","kk","n","d","tt","r","m","b","pp","s","ss","","j","jj","ch","k","t","p","h"
    };
    static const char* kMed[21] = {
        "a","ae","ya","yae","eo","e","yeo","ye","o","wa","wae","oe","yo","u","wo","we","wi","yu","eu","ui","i"
    };
    static const char* kFin[28] = {
        "","k","k","k","n","n","n","t","l","k","m","p","s","t","p","l","m","p","p","t","t","ng","t","t","k","t","p","t"
    };
    const uint32_t s = cp - 0xAC00;
    const uint32_t l = s / (21 * 28);
    const uint32_t v = (s % (21 * 28)) / 28;
    const uint32_t t = s % 28;
    std::string res = kInit[l];
    res += kMed[v];
    res += kFin[t];
    return res;
}

const char* cyrillicToLatin(uint32_t cp) {
    switch (cp) {
    case 0x0410: case 0x0430: return "a";
    case 0x0411: case 0x0431: return "b";
    case 0x0412: case 0x0432: return "v";
    case 0x0413: case 0x0433: return "g";
    case 0x0414: case 0x0434: return "d";
    case 0x0415: case 0x0435: return "e";
    case 0x0401: case 0x0451: return "yo";
    case 0x0416: case 0x0436: return "zh";
    case 0x0417: case 0x0437: return "z";
    case 0x0418: case 0x0438: return "i";
    case 0x0419: case 0x0439: return "y";
    case 0x041A: case 0x043A: return "k";
    case 0x041B: case 0x043B: return "l";
    case 0x041C: case 0x043C: return "m";
    case 0x041D: case 0x043D: return "n";
    case 0x041E: case 0x043E: return "o";
    case 0x041F: case 0x043F: return "p";
    case 0x0420: case 0x0440: return "r";
    case 0x0421: case 0x0441: return "s";
    case 0x0422: case 0x0442: return "t";
    case 0x0423: case 0x0443: return "u";
    case 0x0424: case 0x0444: return "f";
    case 0x0425: case 0x0445: return "kh";
    case 0x0426: case 0x0446: return "ts";
    case 0x0427: case 0x0447: return "ch";
    case 0x0428: case 0x0448: return "sh";
    case 0x0429: case 0x0449: return "shch";
    case 0x042A: case 0x044A: return "";
    case 0x042B: case 0x044B: return "y";
    case 0x042C: case 0x044C: return "";
    case 0x042D: case 0x044D: return "e";
    case 0x042E: case 0x044E: return "yu";
    case 0x042F: case 0x044F: return "ya";
    case 0x0406: case 0x0456: return "i";
    case 0x0407: case 0x0457: return "yi";
    case 0x0404: case 0x0454: return "ye";
    default: return nullptr;
    }
}

const char* greekToLatin(uint32_t cp) {
    switch (cp) {
    case 0x0391: case 0x03B1: case 0x03AC: return "a";
    case 0x0392: case 0x03B2: return "v";
    case 0x0393: case 0x03B3: return "g";
    case 0x0394: case 0x03B4: return "d";
    case 0x0395: case 0x03B5: case 0x03AD: return "e";
    case 0x0396: case 0x03B6: return "z";
    case 0x0397: case 0x03B7: case 0x03AE: return "i";
    case 0x0398: case 0x03B8: return "th";
    case 0x0399: case 0x03B9: case 0x03AF: return "i";
    case 0x039A: case 0x03BA: return "k";
    case 0x039B: case 0x03BB: return "l";
    case 0x039C: case 0x03BC: return "m";
    case 0x039D: case 0x03BD: return "n";
    case 0x039E: case 0x03BE: return "x";
    case 0x039F: case 0x03BF: case 0x03CC: return "o";
    case 0x03A0: case 0x03C0: return "p";
    case 0x03A1: case 0x03C1: return "r";
    case 0x03A3: case 0x03C3: case 0x03C2: return "s";
    case 0x03A4: case 0x03C4: return "t";
    case 0x03A5: case 0x03C5: case 0x03CD: return "y";
    case 0x03A6: case 0x03C6: return "f";
    case 0x03A7: case 0x03C7: return "ch";
    case 0x03A8: case 0x03C8: return "ps";
    case 0x03A9: case 0x03C9: case 0x03CE: return "o";
    default: return nullptr;
    }
}

std::string cleanSpaces(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    bool prevSpace = true;
    for (char ch : in) {
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
            if (!prevSpace) { out.push_back(' '); prevSpace = true; }
        } else {
            out.push_back(ch);
            prevSpace = false;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

} // namespace

bool hasNonLatinScript(const std::string& utf8) {
    for (uint32_t cp : decodeUtf8(utf8)) {
        if (isNonLatinCp(cp)) return true;
    }
    return false;
}

bool hasJapaneseKana(const std::string& utf8) {
    for (uint32_t cp : decodeUtf8(utf8)) {
        if (isKana(cp)) return true;
    }
    return false;
}

const char* lookupSortedReading(const TransliteratorData::CjkReading* arr, size_t count, uint32_t cp) {
    auto it = std::lower_bound(
        arr, arr + count, cp,
        [](const TransliteratorData::CjkReading& e, uint32_t key) { return e.cp < key; });
    if (it != arr + count && it->cp == cp) return it->reading;
    return nullptr;
}

const char* lookupKanjiRomaji(uint32_t cp) {
    return lookupSortedReading(TransliteratorData::kKanjiRomaji,
                               std::size(TransliteratorData::kKanjiRomaji), cp);
}

const char* lookupHanziPinyin(uint32_t cp) {
    return lookupSortedReading(TransliteratorData::kHanziPinyin,
                               std::size(TransliteratorData::kHanziPinyin), cp);
}

std::string transliterateLine(const std::string& utf8, bool preferJapanese) {
    if (!hasNonLatinScript(utf8)) return {};
    const auto cps = decodeUtf8(utf8);
    const bool jpMode = preferJapanese || hasJapaneseKana(utf8);
    const auto& km = kanaMap();
    const auto& jc = jpCompounds();
    const auto& pm = pinyinMap();

    std::string out;
    out.reserve(utf8.size() * 2);

    auto pushSpace = [&]() {
        if (!out.empty() && out.back() != ' ' && out.back() != '\'') out.push_back(' ');
    };

    size_t i = 0, n = cps.size();
    bool geminateNext = false;
    while (i < n) {
        uint32_t cp = cps[i];

        // Dấu câu toàn chiều rộng CJK (。、「」…)
        if (cp == 0x3000 || cp == 0x00A0) { pushSpace(); ++i; continue; }
        if (cp == 0x3001 || cp == 0xFF0C) { out += ", "; ++i; continue; }
        if (cp == 0x3002 || cp == 0xFF0E) { out += ". "; ++i; continue; }
        if (cp == 0xFF01) { out += "! "; ++i; continue; }
        if (cp == 0xFF1F) { out += "? "; ++i; continue; }

        // Sokuon (っ / ッ) gấp đôi phụ âm kế tiếp
        if (cp == 0x3063 || cp == 0x30C3) {
            geminateNext = true;
            ++i;
            continue;
        }
        // Dấu kéo dài nguyên âm (ー)
        if (cp == 0x30FC) {
            if (!out.empty()) {
                char last = out.back();
                if (last == 'a' || last == 'i' || last == 'u' || last == 'e' || last == 'o') {
                    out.push_back(last == 'o' ? 'u' : last);
                }
            }
            ++i;
            continue;
        }

        // Kana (Hiragana / Katakana)
        if (isKana(cp)) {
            if (i + 1 < n && isKana(cps[i + 1])) {
                std::string pair = cpToUtf8(kataToHira(cp)) + cpToUtf8(kataToHira(cps[i + 1]));
                auto it = km.find(pair);
                if (it != km.end()) {
                    const char* rom = it->second;
                    if (geminateNext && rom[0] != '\0') out.push_back(rom[0]);
                    geminateNext = false;
                    out += rom;
                    i += 2;
                    continue;
                }
            }
            std::string single = cpToUtf8(kataToHira(cp));
            auto it = km.find(single);
            if (it != km.end()) {
                const char* rom = it->second;
                if (geminateNext && rom[0] != '\0') out.push_back(rom[0]);
                geminateNext = false;
                out += rom;
                // Ngắt khoảng nhẹ sau trợ từ kết thúc chữ để dễ đọc
                if ((single == "は" || single == "が" || single == "を" || single == "の" || single == "に") &&
                    i + 1 < n && (isCjk(cps[i + 1]) || isKana(cps[i + 1]))) {
                    // giữ 'は' đọc là "ha"/"wa" nhẹ nhàng, thêm dấu cách sau cụm
                }
                ++i;
                continue;
            }
        }

        // Từ ghép & Kanji tiếng Nhật
        if (jpMode && isCjk(cp)) {
            bool matched = false;
            std::string restUtf8;
            const size_t maxLook = std::min<size_t>(n - i, 6);
            for (size_t k = 0; k < maxLook; ++k) appendUtf8(restUtf8, cps[i + k]);

            for (const auto& kv : jc) {
                if (restUtf8.rfind(kv.first, 0) == 0) {
                    pushSpace();
                    if (geminateNext && kv.second[0] != '\0') out.push_back(kv.second[0]);
                    geminateNext = false;
                    out += kv.second;
                    if (isCjk(cps[i])) pushSpace();
                    const size_t adv = decodeUtf8(kv.first).size();
                    i += adv;
                    matched = true;
                    break;
                }
            }
            if (matched) continue;

            // Tra bảng Kanji tiếng Nhật đầy đủ (Unihan), fallback Pinyin nếu cần
            const char* reading = lookupKanjiRomaji(cp);
            if (!reading) {
                auto pit = pm.find(cp);
                if (pit != pm.end()) reading = pit->second;
            }
            if (!reading) reading = lookupHanziPinyin(cp);
            if (reading && reading[0] != '\0') {
                pushSpace();
                if (geminateNext) out.push_back(reading[0]);
                geminateNext = false;
                out += reading;
                pushSpace();
            } else {
                geminateNext = false;
                appendUtf8(out, cp);
            }
            ++i;
            continue;
        }

        // Chữ Hán (Trung) -> Pinyin đầy đủ (Unihan)
        if (isCjk(cp)) {
            geminateNext = false;
            const char* reading = nullptr;
            auto pit = pm.find(cp);
            if (pit != pm.end()) reading = pit->second;
            if (!reading) reading = lookupHanziPinyin(cp);
            if (!reading) reading = lookupKanjiRomaji(cp);
            if (reading && reading[0] != '\0') {
                pushSpace();
                out += reading;
                pushSpace();
            } else {
                appendUtf8(out, cp);
            }
            ++i;
            continue;
        }

        // Hangul (Hàn) -> Revised Romanization cho toàn bộ 11.172 âm tiết
        if (cp >= 0xAC00 && cp <= 0xD7AF) {
            geminateNext = false;
            out += hangulSyllableToRoman(cp);
            if (i + 1 < n && cps[i + 1] >= 0xAC00 && cps[i + 1] <= 0xD7AF) {
                // Giữ liền âm tiết trong cùng 1 từ tiếng Hàn
            } else {
                pushSpace();
            }
            ++i;
            continue;
        }

        // Cyrillic (Nga / Ukraina...)
        if (isCyrillic(cp)) {
            geminateNext = false;
            if (const char* tr = cyrillicToLatin(cp)) out += tr;
            else appendUtf8(out, cp);
            ++i;
            continue;
        }

        // Hy Lạp
        if (isGreek(cp)) {
            geminateNext = false;
            if (const char* tr = greekToLatin(cp)) out += tr;
            else appendUtf8(out, cp);
            ++i;
            continue;
        }

        // Ký tự ASCII / Latinh / dấu câu giữ nguyên
        geminateNext = false;
        appendUtf8(out, cp);
        ++i;
    }

    return cleanSpaces(out);
}

std::vector<std::string> transliterateLines(const std::vector<std::string>& lines) {
    bool songHasKana = false;
    for (const auto& line : lines) {
        if (hasJapaneseKana(line)) { songHasKana = true; break; }
    }
    std::vector<std::string> res;
    res.reserve(lines.size());
    for (const auto& line : lines) {
        res.push_back(transliterateLine(line, songHasKana));
    }
    return res;
}

} // namespace Transliterator
