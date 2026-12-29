# Deteccion de tipografias en `a/` (headless)

Generado: 2026-12-27 03:02:26

## Cobertura

- Imagenes encontradas (recursivo): **99**
- Imagenes procesadas: **99**
- Con tipografia detectada: **98**
- Sin texto: **1**
- Con error: **0**
- Catalogo usado: **2799 fuentes** (full)
- Pesos: glifos 0.75, tipografia 0.25, Koma 0.0

## Fuentes de datos

- A) Similitud de glifos/plantillas (NCC + Dice + perfiles de proyeccion) en Python/PIL.
- B) Caracteristicas tipograficas de imagen (aspecto, grosor, densidad, serif/sans, espaciado), peso 0.25.
- C) Motor local Koma --font-match (plantillas C++/Qt offscreen) (no activado en esta corrida).
- D) API web WhatFontIs/WhatTheFont: sin clave; bloqueo documentado en bloqueos.json.
- E) Modelo local preentrenado de fuentes: no existe offline; modelos ONNX presentes son OCR de texto.
- F) Catalogo: assets/fonts, online-fonts (20 proveedores), letras edicion manga-comics, C:/Windows/Fonts y Fontsource (descargado).

## Resultado por imagen

| # | Imagen | Texto OCR | Tipografia detectada | Conf. | Margen | Alternativas top-5 (familia: puntaje) |
|---|--------|-----------|----------------------|-------|--------|----------------------------------------|
| 1 | `a/[Libi-Dos] Gravity Fallsf/01_sample_d888487d97ae384b624b329a7ec1276d.png` | is the closest thing that i have | Comic Roasting | 32% | 0.009 | Comic Roasting 32%; BadaBoom BB 31%; Astounder Squared BB 31%; BloodyMurder BB 30%; Kenyan Coffee 30% |
| 2 | `a/[Libi-Dos] Gravity Fallsf/02_sample_c7091ea4baba51c2a9c7f442cb9f5704.png` | A CAN SWALLOW IT WHOLE | The Alarm | 27% | 0.003 | The Alarm 27%; DJB File Folder Labels 27%; BULKY BOOK 26%; The Sound of Truth 25%; KG Call Me Maybe -skinny 24% |
| 3 | `a/[Libi-Dos] Gravity Fallsf/03_sample_bf9f2e3ee73e648032a06dca37a77624.png` | OWWW COME ON DIPPER, YOU WERE GOING VER... | Beginning of Summer | 44% | 0.038 | Beginning of Summer 44%; KG Satisfied Script Alt 41%; CF Final Conflict 39%; Sophmore Year 39%; Yellowjacket Condensed 36% |
| 4 | `a/[Libi-Dos] Gravity Fallsf/04_sample_a89de66f66efce6a243e1fb78064f8ea.png` | YOUR ONLY FUNCTION IS MAKE ME CUM AND | DK Scrawny Cat | 49% | 0.035 | DK Scrawny Cat 49%; Shin Akiba punx 45%; aaaiight! fat 45%; I Want My TTR! Condensed 45%; aaaiight! 44% |
| 5 | `a/[Libi-Dos] Gravity Fallsf/05_sample_9e46d80c77055ea533c2d3c220f538a9.png` | whole town, even counting Wendy's. | Greg's Hand | 34% | 0.004 | Greg's Hand 34%; News Junkie DEMO 33%; Farid 33%; WanderlustLettersW01-Rg 33%; DK Rumpelstiltskin 32% |
| 6 | `a/[Libi-Dos] Gravity Fallsf/06_sample_a792c8fa6feff5886d9bd84f0fd71327.png` | OHFOP THE LOVE OFGOD! | Grim Ghost Rotalic | 25% | 0.003 | Grim Ghost Rotalic 25%; TabletGothicCompressedW01-Hv 25%; Kenyan Coffee 25%; Komika Jam 24%; Brushed 24% |
| 7 | `a/[Libi-Dos] Gravity Fallsf/07_sample_c46efc971e103a212d35ef258d77a40d.png` | CAて | Reggae One | 29% | 0.008 | Reggae One 29%; Yusei Magic 28%; Arial Unicode MS 23%; Darumadrop One 23%; Noto Sans JP 22% |
| 8 | `a/[Libi-Dos] Gravity Fallsf/08_sample_6ffffe3ea2562fe1bc2957ad1210f209.png` | ME-B-OAAALO | Kennebunkport Condensed — Condensed | 38% | 0.008 | Kennebunkport Condensed 38%; KG Flavor And Frames Six 38%; Happy Happy 36%; InAndOutBlackW00-Regular 35%; Who asks Satan 35% |
| 9 | `a/[Libi-Dos] Gravity Fallsf/09_sample_a7554b02bd774cb363708eb99afb7789.png` | everything with your mounth little brother | KG Les Bouquinistes de Paris | 30% | 0.002 | KG Les Bouquinistes de Paris 30%; Farid 30%; Zenzai Itachi 30%; Zenzai Itacha 29%; Zenzai Itache 29% |
| 10 | `a/[Libi-Dos] Gravity Fallsf/10_501651f214892e082b8e5648e0b3cdd0.png` | THAT DANGLING COCK | DJB Meet Me at My Locker | 30% | 0.009 | DJB Meet Me at My Locker 30%; BULKY BOOK 29%; DJB HeatherG 29%; TheCarpenterBlackW00-Rg 29%; MF Love Dings 28% |
| 11 | `a/[Libi-Dos] Gravity Fallsf/11_adfe062167d716ee9cfad01dc77509d3.png` | interesting. Anyways. you think you can... | KG Les Bouquinistes de Paris | 34% | 0.018 | KG Les Bouquinistes de Paris 34%; News Junkie DEMO 33%; DJB My Boyfriend's Handwriting 32%; brush-tipTexe TRIAL 32%; DJB The Font that is Liz 32% |
| 12 | `a/[Libi-Dos] Gravity Fallsf/12_8181793413f0d8e6bd778113782e469f.png` | an ancient legend of tis town. you folw... | Charmonman — Bold | 20% | 0.005 | Charmonman 20%; TheCarpenterBlackW00-Rg 19%; Miama 19%; StartlingFontOpen 19%; DJB File Folder Labels 18% |
| 13 | `a/[Libi-Dos] Gravity Fallsf/13_f080dd19f762c138588c8ee9abd61073.png` | ILL RAPE | Beyond The Mountains | 49% | 0.017 | Beyond The Mountains 49%; CF Final Conflict 47%; Bakery 45%; aaaiight! fat 45%; AveAve BB 44% |
| 14 | `a/[Libi-Dos] Gravity Fallsf/14_sample_60246bb1e614cb3d5a09379bf2ad7b38.png` | look HoW i ToCk YoUR CRUSH | SecretOrigins Rough BB — Italic | 44% | 0.014 | SecretOrigins Rough BB 44%; SecretOrigins BB 42%; Kenyan Coffee 41%; CARTOON ANIMATION 40%; KG A Little Swag 38% |
| 15 | `a/[Libi-Dos] Gravity Fallsf/15_sample_0494c2b0218c08a7a81ea46f930df3e5.png` | New folm Thar | TheCarpenterBlackW00-Rg | 39% | 0.006 | TheCarpenterBlackW00-Rg 39%; Lost in Wild 38%; Bakery 34%; PowderScriptBlackW00-Rg 33%; Liar Script 33% |
| 16 | `a/en/001.jpg` | DEVELOPED IN THIS ERA | CCComicrazy | 73% | 0.000 | CCComicrazy 73%; CCComicrazy-Roman 73%; CCCodeMonkey 73%; Komika Text 72%; Toon Town Industrial Cond 71% |
| 17 | `a/en/009_1_8t_P.png` | YEA! TELL YOU WHATILL PARTICIPATE | Edo SZ | 45% | 0.009 | Edo SZ 45%; SanDiego 04 BB Phat 44%; CCPascualFerry 43%; blzee 43%; Comic Gecko 43% |
| 18 | `a/en/010_1_9t_P.png` | UWAAAH...SO EARLY... | DK Smiling Cat | 63% | 0.007 | DK Smiling Cat 63%; San Diego 2002 62%; CCMoritat 60%; Adam Warren pro 59%; CCDashDecent 59% |
| 19 | `a/en/011_1_10t_P.png` | KINDA CRAZY THAT THEY'D DELIVER | Yellowjacket Condensed — Condensed | 40% | 0.015 | Yellowjacket Condensed 40%; Who asks Satan 38%; Asphalts Display (Personal Use) 36%; InAndOutBlackW00-Regular 36%; CF Final Conflict 35% |
| 20 | `a/en/012_1_11t_P.png` | @AVERAGEEE | CCAncientAstronaut | 52% | 0.010 | CCAncientAstronaut 52%; Courier New 51%; Elephant 50%; Quick Run 50%; Courier Prime 50% |
| 21 | `a/en/013_1_12t_P.png` | BALREADYALMOST LOST THIS MORNING.. | BadaBoom BB | 36% | 0.009 | BadaBoom BB 36%; Entrails BB 35%; CCAbsolutelyFabulous 34%; Adam Warren pro Bold Italic 33%; CCSlaphappyOpen 33% |
| 22 | `a/en/014_1_13t_P.png` | A'BOX THATI'CONTAINED THIS.COLLAR | DK Pardesi | 50% | 0.008 | DK Pardesi 50%; Feast of Flesh BB 49%; CCVictorySpeechLower 47%; Mucky Sans 46%; Big Bloke BB 45% |
| 23 | `a/en/015_1_14t_P.png` | KINDA SAID THE FIRST THING THAT | Edo | 50% | 0.007 | Edo 50%; LeviReBrushed 49%; Flood Std 49%; CCShake 49%; DK Motley Crew 49% |
| 24 | `a/en/016_1_15t_P.png` | YOL'DIMMEDIATELYSTRESS OUT | KG Chasing Cars | 43% | 0.004 | KG Chasing Cars 43%; DJB File Folder Labels 42%; Playbill 41%; KG A Little Swag 40%; Kenyan Coffee 39% |
| 25 | `a/en/017_1_16t_P.png` | ALRIGHT, ITHINK IGOTIT! | Edo | 50% | 0.026 | Edo 50%; SmackAttack BB 47%; Komika Slick 46%; Komika Axis 45%; Piekos Professional BB 45% |
| 26 | `a/en/018_2t_P.png` | WHATEVERJUST PLAY STHELSE | Signor W01 Ultra | 51% | 0.003 | Signor W01 Ultra 51%; Chicle 51%; Mr Dafoe 48%; Feast of Flesh BB 48%; SignorW01-Regular 47% |
| 27 | `a/en/14_STARBREAKER_EN_PAGE_014.png` | IF ITS NOT OBVIOUS, JUST MAKING SURE HE... | Parisien Night | 25% | 0.027 | Parisien Night 25%; Bakery 22%; DJB Brit's Thick Pen 21%; Beyond The Mountains 21%; Moonlights on the Beach 21% |
| 28 | `a/en/1822_2026_06_15_Wendys_Dream_1871_1885_by_AlavGTS_1345383663_4.webp` | REPORT TO FILL OUT. HOPE WE GET TO SEE ... | Robo Pimp Slap | 28% | 0.007 | Robo Pimp Slap 28%; Havent Slept in Two Days Shadow 27%; KG WhY yOu GoTtA Be So MeAn 2 25%; Havent Slept in Two Days 25%; SecretOrigins BB 25% |
| 29 | `a/en/18_STARBREAKER_EN_PAGE_018.png` | patreon.com/MrMeLted | OCR A Extended | 65% | 0.114 | OCR A Extended 65%; CCElephantmenGreat 54%; Verdana 53%; Cartoon Fun 53%; Russo One 52% |
| 30 | `a/en/1902_2026_07_30_Wendys_Dream_1938_1947_by_AlavGTS_1362507911_2.webp` | BEL WENT TO THE CLOSEST MIRROR TO BEGIN... | Humbucker Nasty | 31% | 0.000 | Humbucker Nasty 31%; Baby Kruffy 31%; IndieStar BB 31%; Zooom BB 31%; Curvy Thins 30% |
| 31 | `a/en/1997_2026_09_23_Wendys_Dream_2018_2035_by_AlavGTS_1383946177_18.webp` | OF THE HOUSE WITHOUT DAMAGING | BULKY BOOK — One | 26% | 0.005 | BULKY BOOK 26%; Bakery 26%; DJB Meet Me at My Locker 25%; AwayFont 25%; KG Begin Again 24% |
| 32 | `a/en/244.jpg` | REALLY SEE HER, OR ARE YOU JUST | Twelve Ton Goldfish | 39% | 0.005 | Twelve Ton Goldfish 39%; DK Kempoka 39%; Yellowjacket Condensed 39%; Havent Slept in Two Days Shadow 38%; DK Trollslayer 37% |
| 33 | `a/en/30_STARBREAKER_EN_PAGE_030.png` | patreon . com/MrMelted | Lucida Sans Typewriter — Bold | 60% | 0.004 | Lucida Sans Typewriter 60%; CCBackBeat 59%; Arial Rounded MT Bold 57%; Trebuchet MS 57%; TrebuchetW01-Bold 57% |
| 34 | `a/en/32_STARBREAKER_EN_PAGE_032.png` | patreon.com/MrMeltec | Bungee Layers — Shade | 69% | 0.033 | Bungee Layers 69%; Passion One 65%; Signor W01 Ultra 59%; Monumental Fill 59%; Modak 59% |
| 35 | `a/en/OKF-6.jpg` | when he realized Emily was barefoot but... | Lucida Sans — Demibold Italic | 84% | 0.089 | Lucida Sans 84%; Artifakt Element 75%; Atkinson Hyperlegible 70%; Trebuchet MS 69%; Franklin Gothic Demi 67% |
| 36 | `a/en/coming_off.webp` | IA | Toon Town Industrial Cond Ital — Cond Ital | 67% | 0.004 | Toon Town Industrial Cond Ital 67%; CCCodeMonkey 66%; battle breath 66%; CCCleanCutKid 63%; Knewave 62% |
| 37 | `a/en/image0.webp` | STEP | Xtradex | 65% | 0.012 | Xtradex 65%; Kraash Black 63%; Feast of Flesh BB 63%; Asphalts Display (Personal Use) 62%; BloodyMurder BB 60% |
| 38 | `a/en/my_mega_micro_life_8_6_by_boomgts_dhrlv31-fullview.jpg` | AH, THE PRICELESSNESS | DK Charons Obol | 36% | 0.015 | DK Charons Obol 36%; Beginning of Summer 35%; DK Trollslayer 35%; Monsterama Expanded 34%; aaaiight! 34% |
| 39 | `a/en/ttkxwb26bt9e1.jpg` | lettering | ClownTeeth BB | 61% | 0.000 | ClownTeeth BB 61%; Boogaloo 60%; SalamanderScriptBoldW01-Rg 59%; Kiyomori DEMO 58%; Clairvoyant BB 58% |
| 40 | `a/ja/0009.jpg` | つけてください! | Mochiy Pop P One | 11% | 0.009 | Mochiy Pop P One 11%; Rock 3D 10%; Cherry Bomb One 10%; Train One 10%; Darumadrop One 10% |
| 41 | `a/ja/Captura_de_tela_2026-12-14_164857.webp` | 试·文芸部。 | Malgun Gothic | 16% | 0.003 | Malgun Gothic 16%; Noto Sans SC 15%; Yusei Magic 14%; Noto Sans JP 14%; Noto Sans KR 14% |
| 42 | `a/ja/corocoro_15-05.webp` | HP 90 | CCElephantmenGreat | 74% | 0.009 | CCElephantmenGreat 74%; Voice Activated BB 73%; Swis721 Ex BT 71%; Black Ops One 71%; Verdana 70% |
| 43 | `a/ja/images.jpg` | 終わりのセラフ | Rampart One | 29% | 0.003 | Rampart One 29%; x8y12pxDenkiChip 29%; Yusei Magic 28%; BIZ UDPMincho 26%; Cherry Bomb One 26% |
| 44 | `a/ja/imagme.webp` | 巡バアマ | Malgun Gothic — Bold | 39% | 0.017 | Malgun Gothic 39%; GL-NovantiquaMinamoto Medium 37%; Nagino 35%; Yusei Magic 35%; Child Fun Sans 35% |
| 45 | `a/ja/imasge.webp` | トインの添え物のホワイトアス | Hina Mincho | 18% | 0.002 | Hina Mincho 18%; Champagne & Limousines 18%; Early Summer Serif VF 17%; GL-CurulMinamoto Light 17%; Yomogi 17% |
| 46 | `a/ja/imsage.webp` | I3m | Gill Sans MT Ext Condensed Bold | 42% | 0.000 | Gill Sans MT Ext Condensed Bold 42%; Sweet Hipster 42%; Kurato 40%; HelloBoomerang 40%; DK Aint Nothing Fancy 40% |
| 47 | `a/ko/02_0001b.jpg` | LIWAAAH?! | CCComicrazy — Bold | 56% | 0.009 | CCComicrazy 56%; PlaytimeWithHotToddiesOblique 55%; CCSamaritanLowerW00-Regular 55%; Laffayette Comic Pro 55%; Helsinki 54% |
| 48 | `a/ko/Screenshot_2026-10-24_212312.webp` | 비슷한 직로근무라시는분있나오ㅠ ??? | Dokdo | 38% | 0.011 | Dokdo 38%; Cute Font 37%; Yeon Sung 37%; Kirang Haerang 37%; East Sea Dokdo 33% |
| 49 | `a/ko/Screenshot_20260718_182844_Drive.webp` | 미친는 소리 들을만큼? | East Sea Dokdo | 24% | 0.023 | East Sea Dokdo 24%; Yeon Sung 21%; Kirang Haerang 20%; Gasoek One 18%; Malgun Gothic 17% |
| 50 | `a/ko/Screenshot_20261011_205704.webp` | 다음 화 주세요 | Dongle | 43% | 0.003 | Dongle 43%; Yeon Sung 42%; Kirang Haerang 40%; East Sea Dokdo 39%; Cute Font 37% |
| 51 | `a/ko/image0 (2).webp` | 너무 많이 썩어있어요 | Bagel Fat One | 69% | 0.002 | Bagel Fat One 69%; Hahmlet 68%; Jua 65%; x10y12pxDenkiChipHangul 64%; Noto Sans KR 64% |
| 52 | `a/ko/sin-texto/image.webp` | — | — (sin_texto) | — | — | — |
| 53 | `a/ocr-test/blurred-scan.png` | This text was blurred like a bad scan. | Passion — Bold | 70% | 0.022 | Passion 70%; Roboto 68%; Microsoft Sans Serif 67%; Arial 67%; CCDashDecent 67% |
| 54 | `a/ocr-test/clean-printed-paragraph.png` | wind speed, water temperature, and visi... | CCLegendaryLegerdemain | 81% | 0.099 | CCLegendaryLegerdemain 81%; Open Sans 71%; Atkinson Hyperlegible 68%; Franklin Gothic Book 68%; Franklin Gothic Demi 67% |
| 55 | `a/ocr-test/dense-many-lines.png` | Line number 1: this is a dense block of... | Swis721 BT — Bold | 58% | 0.009 | Swis721 BT 58%; Arial 57%; Franklin Gothic Medium 55%; CCLegendaryLegerdemain 53%; Street Corner 51% |
| 56 | `a/ocr-test/dotted-leaders.png` | Chapter Three . | Pek Komik Sans — Medium | 52% | 0.012 | Pek Komik Sans 52%; ZCOOL KuaiLe 51%; DisplayOTF 46%; Swis721 Ex BT 45%; Lucida Sans Typewriter 43% |
| 57 | `a/ocr-test/faded-worn-photocopy.png` | Some parts are lighter than others. | Microsoft Sans Serif | 85% | 0.001 | Microsoft Sans Serif 85%; Helvetica Neue 85%; Arial 85%; Swis721 BT 85%; Arial Unicode MS 85% |
| 58 | `a/ocr-test/filedone-phone-photo.jpg` | night and the renewal of the lift servi... | TheCarpenterRegularW00-Rg | 26% | 0.008 | TheCarpenterRegularW00-Rg 26%; Mrs Saint Delafield 25%; Charmonman 25%; MercuryScriptBoldW01-Rg 24%; Sue Ellen Francisco 24% |
| 59 | `a/ocr-test/filedone-scanned-page.jpg` | Questions about this work can be sent t... | Ignite the Light | 42% | 0.022 | Ignite the Light 42%; Lazy Spring Day Demo 40%; Cissanthemos 40%; DK Joe Schmoe 37%; KG Les Bouquinistes de Paris 37% |
| 60 | `a/ocr-test/hdc2021-blur-example.jpg` | tbGtO H RJ sS | Mikhak VF | 54% | 0.000 | Mikhak VF 54%; Mikhak-FD VF 54%; Boom Tank 54%; Sniglet 53%; SequentialistBB 53% |
| 61 | `a/ocr-test/heavy-jpeg-artifacts.jpg` | Heavy JPEG compression creates artifacts. | Arial | 84% | 0.015 | Arial 84%; Microsoft Sans Serif 83%; Arial Unicode MS 80%; Swis721 BT 74%; Balsamiq Sans 68% |
| 62 | `a/ocr-test/inverted-white-on-dark.png` | This is common in manga and comics. | KG Red Hands | 65% | 0.021 | KG Red Hands 65%; Raleway 63%; CCDashDecent 58%; Righteous 57%; CCLegendaryLegerdemain 57% |
| 63 | `a/ocr-test/jpeg-compression-artifacts.jpg` | Edges and small glyphs under compressio... | Raleway — SemiBold | 64% | 0.028 | Raleway 64%; Lucida Sans 61%; Swis721 BT 61%; Swis721 Blk BT 60%; CCLegendaryLegerdemain 59% |
| 64 | `a/ocr-test/low-contrast-scan.png` | Low contrast text can disappear when a ... | CCLegendaryLegerdemain — Bold | 75% | 0.008 | CCLegendaryLegerdemain 75%; Expressway 74%; Lucida Sans 73%; Bakbak One 73%; MS Reference Sans Serif 72% |
| 65 | `a/ocr-test/mixed-layout-checklist.png` | Complete the inspection before 16:00. K... | Borel | 43% | 0.001 | Borel 43%; Just tell me what 43%; Mero The Hero 42%; Dehasta Momentos 42%; gantz font 41% |
| 66 | `a/ocr-test/mixed-sizes-title-body.png` | This is the first body paragraph under ... | Arial Unicode MS | 55% | 0.024 | Arial Unicode MS 55%; Balsamiq Sans 53%; Calibri 52%; Apfel Grotezk 52%; Arial 51% |
| 67 | `a/ocr-test/multi-paragraph-tight.png` | It should still be detected as a separa... | DisplayOTF | 46% | 0.016 | DisplayOTF 46%; Fontdinerdotcom Luvable 45%; Metrosant 42%; Patrick Hand SC 42%; ZCOOL KuaiLe 41% |
| 68 | `a/ocr-test/narrow-column-bubble.png` | happening | Revenger Light BB | 45% | 0.017 | Revenger Light BB 45%; Swis721 Ex BT 43%; Metrosant 42%; PeachesandCreamCapsW95-Rg 42%; CCKissAndTellInt 42% |
| 69 | `a/ocr-test/paragraphs-big-gaps.png` | Paragraph two after a big gap. | Arial | 69% | 0.002 | Arial 69%; Arial Unicode MS 69%; Franklin Gothic Medium 68%; ProximaNovaSoftW03-Bold 67%; Balsamiq Sans 67% |
| 70 | `a/ocr-test/phone-lowres-noisy.jpg` | Text is a bit small here. | Swis721 BlkCn BT — Black | 73% | 0.065 | Swis721 BlkCn BT 73%; CCElephantmenTall 66%; Artifakt Element 65%; KG Second Chances Solid 64%; Passion One 63% |
| 71 | `a/ocr-test/rotated-180.png` | umop ap! sdn s! ixa] s! ul | CCCutthroat | 44% | 0.006 | CCCutthroat 44%; CCHush Hush Italic 44%; Bowlby One SC 42%; Polygon Party 39%; Swis721 Ex BT 38% |
| 72 | `a/ocr-test/rotated-90-degrees.png` | Use orientation detection before OCR. | KG Call Me Maybe -skinny | 19% | 0.006 | KG Call Me Maybe -skinny 19%; Saker Sans Thin PERSONAL USE 19%; KG Call Me Maybe 18%; DJB BEAN POLE 17%; KG Red Hands Outline 16% |
| 73 | `a/ocr-test/salt-pepper-noise.png` | Random black and white dots appear. | Charmonman — Bold | 52% | 0.061 | Charmonman 52%; Farid 46%; TheCarpenterBlackW00-Rg 46%; Lost in Wild 44%; PowderScriptBlackW00-Rg 42% |
| 74 | `a/ocr-test/serial-confusables.png` | Serial numbers and confusable characters | Swis721 Blk BT — Black | 81% | 0.011 | Swis721 Blk BT 81%; Verdana 80%; Rockwell 64%; Russo One 63%; Swis721 Ex BT 61% |
| 75 | `a/ocr-test/shadow-gradient.png` | Detection must handle the gradient. | Swis721 BT — Roman | 83% | 0.003 | Swis721 BT 83%; Arial 83%; Microsoft Sans Serif 82%; Expressway 81%; Balsamiq Sans 78% |
| 76 | `a/ocr-test/skewed-document.png` | This page is intentionally rotated by 2... | ProximaNovaSoftW03-Bold | 83% | 0.006 | ProximaNovaSoftW03-Bold 83%; CCLegendaryLegerdemain 83%; Reggae One 79%; Arial Rounded MT Bold 77%; LXGW WenKai TC 74% |
| 77 | `a/ocr-test/slightly-skewed.png` | Detecfíon should still separate lines, | DJB The Generic — Bold | 27% | 0.004 | DJB The Generic 27%; PopulaireLight 26%; FISHfingers 25%; Freaky Comment Balloons LT 23%; PopulaireW00-Regular 23% |
| 78 | `a/ocr-test/small-text-sizes.png` | Large heading: OcR validation begins here. | SilverAge LC BB | 73% | 0.018 | SilverAge LC BB 73%; MS Reference Sans Serif 71%; Verdana 71%; Arial 67%; Gotham Narrow 66% |
| 79 | `a/ocr-test/structured-table.png` | Grid lines • decimals • dates | Open Sans — Semibold | 61% | 0.011 | Open Sans 61%; Raleway 60%; Apfel Grotezk 57%; Bakbak One 55%; Artifakt Element 55% |
| 80 | `a/ocr-test/symbols-numbers-mixed.png` | Email: test@example.com Tel: +1 (555) 0... | Swis721 BT — Roman | 57% | 0.036 | Swis721 BT 57%; Open Sans 53%; Trebuchet MS 53%; Arial Rounded MT Bold 53%; Century Gothic 51% |
| 81 | `a/ocr-test/synthetic-receipt.png` | Monospaced retail-style text | Raleway — SemiBold | 63% | 0.005 | Raleway 63%; Fredoka 62%; Fredoka Light 62%; Gotham Narrow 61%; Reggae One 60% |
| 82 | `a/ocr-test/textured-background.png` | The pattern should not confuse detection. | Arial | 85% | 0.005 | Arial 85%; Arial Unicode MS 85%; Microsoft Sans Serif 81%; Helvetica Neue 77%; Swis721 BT 77% |
| 83 | `a/ocr-test/tiny-text-12px.png` | This is very small text at 12px size. I... | Franklin Gothic Medium — Italic | 65% | 0.041 | Franklin Gothic Medium 65%; Arial 61%; Chester Sans 60%; Atkinson Hyperlegible 59%; Cambria 58% |
| 84 | `a/ocr-test/two-column-reading-order.png` | Read left column top-to-bottom, then ri... | Open Sans — Semibold | 62% | 0.006 | Open Sans 62%; TrebuchetW01-Bold 61%; Trebuchet MS 61%; CCLegendaryLegerdemain 59%; Eras Demi ITC 59% |
| 85 | `a/ocr-test/two-columns-clean.png` | Column one second line. | Arial Unicode MS | 67% | 0.001 | Arial Unicode MS 67%; Microsoft Sans Serif 67%; Arial 66%; Swis721 BT 65%; Raleway 63% |
| 86 | `a/ocr-test/uneven-lighting.png` | A photographed page may be bright near ... | Artifakt Element — Bold | 75% | 0.003 | Artifakt Element 75%; Franklin Gothic Medium 75%; Expressway 73%; Franklin Gothic Demi 72%; MS Reference Sans Serif 68% |
| 87 | `a/ocr-test/very-low-contrast-noisy.png` | The background is almost the same color. | Give You Glory | 44% | 0.009 | Give You Glory 44%; Throw My Hands Up in the Air 43%; Lazy Spring Day Demo 42%; Ten Million Fireflies 41%; She Paints Me Blue 40% |
| 88 | `a/ocr-test/very-tight-line-spacing.png` | Line three is very close to line four. | Balsamiq Sans | 66% | 0.005 | Balsamiq Sans 66%; 123Marker 65%; Bahnschrift 65%; Arial Unicode MS 63%; Helvetica Neue 62% |
| 89 | `a/ocr-test/wavy-distortion.png` | A second wavy line follows it. | Microsoft Sans Serif | 69% | 0.002 | Microsoft Sans Serif 69%; Arial 69%; Swis721 BT 69%; Balsamiq Sans 68%; CCFaceFront 67% |
| 90 | `a/ocr-test/wikimedia-test-ocr.jpg` | permis d'avoir des relations suivies et... | Microsoft Uighur — Bold | 76% | 0.050 | Microsoft Uighur 76%; Californian FB 71%; Perpetua 69%; Vollkorn 67%; Bodoni MT 66% |
| 91 | `a/unknown/signboard.webp` | WWWT | Boom Tank Italic — Italic | 39% | 0.005 | Boom Tank Italic 39%; Brushed Traveler 38%; Sedgwick Ave 37%; DJB Me and My Shadow Light 37%; Untitled 36% |
| 92 | `a/zh/02.webp` | 太不要脸了。 | Yusei Magic | 43% | 0.006 | Yusei Magic 43%; Dela Gothic One 43%; Howl Shattered Grotesque 40%; Tiejili SC 40%; Reggae One 39% |
| 93 | `a/zh/03.jpg` | 不会显得不太上进？ | LongZhuTi | 56% | 0.023 | LongZhuTi 56%; Howl Shattered Grotesque 54%; Noto Sans SC 53%; ZCOOL KuaiLe 53%; Tiejili SC 52% |
| 94 | `a/zh/1.png` | т 4 | Sue Ellen Francisco | 53% | 0.035 | Sue Ellen Francisco 53%; Just Another Hand 50%; Manga Speak 49%; Luna 47%; DJB This is Me 2 47% |
| 95 | `a/zh/IMG_2361.webp` | 这种话我出门就忘了。 | KN Yuanmo SC | 46% | 0.012 | KN Yuanmo SC 46%; Child Fun Sans 44%; Arial Unicode MS 40%; Noto Sans SC 39%; LongZhuTi 38% |
| 96 | `a/zh/IMG_9369.webp` | 兔叽与不切 | Tiejili SC | 68% | 0.013 | Tiejili SC 68%; LongZhuTi 67%; ZCOOL KuaiLe 62%; Yusei Magic 62%; Howl Shattered Grotesque 60% |
| 97 | `a/zh/Screenshot 2026-12-09 055915.png` | 前辈调教了半个 | KN Yuanmo SC | 17% | 0.015 | KN Yuanmo SC 17%; Tiejili SC 15%; Noto Sans SC 15%; Xiaolai 15%; LongZhuTi 14% |
| 98 | `a/zh/Screenshot 2026-12-09 064826.png` | MEN | Twelve Ton Goldfish | 52% | 0.008 | Twelve Ton Goldfish 52%; Pigae 51%; Kennebunkport Bold Italic 51%; Monsterama 50%; DK Charons Obol 49% |
| 99 | `a/zh/lastp.webp` | 海死人了，的再招来什么不 | Malgun Gothic — Bold | 20% | 0.008 | Malgun Gothic 20%; Tiejili SC 19%; GL-NovantiquaMinamoto Medium 19%; ZCOOL KuaiLe 18%; Nagino 18% |

## Metricas de ajuste (conjunto de referencia etiquetado)

| Iteracion | Catalogo (tam.) | Pesos (glifos, tipografia, Koma) | Top-1 | Top-5 | Top-10 |
|-----------|-----------------|-----------------------------------|-------|-------|--------|
| it1_sistema_glifos | system (512) | 1.0, 0.0, 0.0 | 3.3% | 3.3% | 6.7% |
| it2_full_glifos_typo | full (2708) | 0.75, 0.25, 0.0 | 90.0% | 90.0% | 90.0% |
| it3_full_koma | full (2708) | 0.65, 0.2, 0.15 | 83.3% | 90.0% | 90.0% |

## Bloqueos y fuentes no disponibles

- API web de identificacion (WhatFontIs/WhatTheFont): Sin clave API de WhatFontIs/WhatTheFont en el entorno. WhatFontIs responde con error de clave; WhatTheFont exige formulario web con subida de imagen y no ofrece API publica sin credenciales.
- Modelo local preentrenado de tipografias: No hay modelo offline de identificacion de tipografias (DeepFont o similar). Los .onnx encontrados (build/models, .deps/models: det, rec, en_rec, cjk_rec...) son PP-OCR de deteccion/reconocimiento de texto, no clasifican la fuente.
- Fuente de catalogo usada: local + Fontsource (tools/font_catalog/download_log.json).

## Notas

- La confianza es el puntaje fusionado 0-100 del mejor candidato; el margen es top1-top2.
- Las alternativas se calculan sobre el catalogo filtrado por cobertura de caracteres del texto OCR.
- La metrica de acierto se mide en el conjunto etiquetado tools/font_reference (ver metricas_historial.json).
