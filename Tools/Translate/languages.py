# code | NLLB-200 code | the language's own name.  The single list: run gen_languages() (build_lang.py --list) to refresh translate.cpp.
TABLE = """
es|spa_Latn|Español
fr|fra_Latn|Français
de|deu_Latn|Deutsch
it|ita_Latn|Italiano
pt|por_Latn|Português
nl|nld_Latn|Nederlands
zh|zho_Hans|中文 (简体)
zt|zho_Hant|中文 (繁體)
yue|yue_Hant|粵語
ja|jpn_Jpan|日本語
ko|kor_Hang|한국어
ru|rus_Cyrl|Русский
uk|ukr_Cyrl|Українська
be|bel_Cyrl|Беларуская
pl|pol_Latn|Polski
cs|ces_Latn|Čeština
sk|slk_Latn|Slovenčina
sl|slv_Latn|Slovenščina
hr|hrv_Latn|Hrvatski
bs|bos_Latn|Bosanski
sr|srp_Cyrl|Српски
mk|mkd_Cyrl|Македонски
bg|bul_Cyrl|Български
ro|ron_Latn|Română
hu|hun_Latn|Magyar
el|ell_Grek|Ελληνικά
sq|als_Latn|Shqip
sv|swe_Latn|Svenska
da|dan_Latn|Dansk
nb|nob_Latn|Norsk
is|isl_Latn|Íslenska
fi|fin_Latn|Suomi
et|est_Latn|Eesti
lv|lvs_Latn|Latviešu
lt|lit_Latn|Lietuvių
ga|gle_Latn|Gaeilge
cy|cym_Latn|Cymraeg
mt|mlt_Latn|Malti
lb|ltz_Latn|Lëtzebuergesch
ca|cat_Latn|Català
gl|glg_Latn|Galego
eu|eus_Latn|Euskara
hi|hin_Deva|हिन्दी
bn|ben_Beng|বাংলা
ur|urd_Arab|اردو
pa|pan_Guru|ਪੰਜਾਬੀ
gu|guj_Gujr|ગુજરાતી
mr|mar_Deva|मराठी
ta|tam_Taml|தமிழ்
te|tel_Telu|తెలుగు
kn|kan_Knda|ಕನ್ನಡ
ml|mal_Mlym|മലയാളം
or|ory_Orya|ଓଡ଼ିଆ
as|asm_Beng|অসমীয়া
ne|npi_Deva|नेपाली
si|sin_Sinh|සිංහල
sa|san_Deva|संस्कृतम्
mai|mai_Deva|मैथिली
sd|snd_Arab|سنڌي
ar|arb_Arab|العربية
fa|pes_Arab|فارسی
prs|prs_Arab|دری
ps|pbt_Arab|پښتو
he|heb_Hebr|עברית
tr|tur_Latn|Türkçe
ku|kmr_Latn|Kurdî
ckb|ckb_Arab|کوردی
hy|hye_Armn|Հայերեն
ka|kat_Geor|ქართული
az|azj_Latn|Azərbaycan
kk|kaz_Cyrl|Қазақша
ky|kir_Cyrl|Кыргызча
uz|uzn_Latn|Oʻzbekcha
tk|tuk_Latn|Türkmençe
tg|tgk_Cyrl|Тоҷикӣ
ug|uig_Arab|ئۇيغۇرچە
mn|khk_Cyrl|Монгол
vi|vie_Latn|Tiếng Việt
th|tha_Thai|ไทย
lo|lao_Laoo|ລາວ
km|khm_Khmr|ខ្មែរ
my|mya_Mymr|မြန်မာ
id|ind_Latn|Bahasa Indonesia
ms|zsm_Latn|Bahasa Melayu
tl|tgl_Latn|Tagalog
jv|jav_Latn|Basa Jawa
su|sun_Latn|Basa Sunda
ceb|ceb_Latn|Cebuano
bo|bod_Tibt|བོད་སྐད
dz|dzo_Tibt|རྫོང་ཁ
sw|swh_Latn|Kiswahili
am|amh_Ethi|አማርኛ
ti|tir_Ethi|ትግርኛ
so|som_Latn|Soomaali
ha|hau_Latn|Hausa
yo|yor_Latn|Yorùbá
ig|ibo_Latn|Igbo
zu|zul_Latn|isiZulu
xh|xho_Latn|isiXhosa
af|afr_Latn|Afrikaans
rw|kin_Latn|Kinyarwanda
sn|sna_Latn|chiShona
mg|plt_Latn|Malagasy
om|gaz_Latn|Afaan Oromoo
eo|epo_Latn|Esperanto
ht|hat_Latn|Kreyòl ayisyen
mi|mri_Latn|Māori
sm|smo_Latn|Gagana Samoa
fj|fij_Latn|Vosa Vakaviti
tpi|tpi_Latn|Tok Pisin
"""
LANGUAGES = [tuple(r.split("|")) for r in TABLE.strip().split("\n")]
