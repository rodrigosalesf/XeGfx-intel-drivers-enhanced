# XeGfx Enhanced · sessão 05 · energia e boost

**Entrega de 30/12/2026 no Acer 46A3.** O XeGfxAccel agora limita a duração do boost contínuo, preserva pedidos recebidos durante a restauração e evita elevar a frequência quando a consulta demora além do prazo ou o mínimo anterior é zero. Zero representa leitura na ponte `xgGtMin`. O medidor rejeita dados ausentes, repetidos fora do intervalo ou de carga da bateria. O sistema instalado permanece no ACI-R1.

**Revisões.** [Base 04B](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/commit/cf343ad819232650d0989507102e5031fbfb6012) · [Temporizador](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/commit/b000bc6) · [Código validado](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/commit/e1267a7fa80091bc00779e41ddffc8a388ac2dbe) · [Roadmap](../continuar.md).

## Resultado dos testes

O modelo invoca o trabalhador de produção com relógio e GPU simulados. Antes, a próxima verificação ficava em 10.100 ou 10.400 ms com retenções de 200 e 500 ms. Agora o pedido vence em 10.000 ms nos dois casos. O agendamento real depende do kernel e da resposta da GPU. O driver tenta novamente em um segundo se a restauração falhar. Pausas maiores que a retenção iniciam outra sequência. Permanecem os padrões de 4.000 µs, 200 ms e 10 s.

A primeira reprodução falhou em oito verificações. A segunda revelou um pedido expirado e 20 falhas do medidor. Após a correção, **12 de 12 trabalhos direcionados passaram**, com 85 fora da seleção e nenhum caso ignorado. Os cinco manifestos, incluindo as reproduções negativas, passaram na verificação de integridade. Há 23 verificações do temporizador e 44 no medidor. A lista reproduzível fica no [roteiro](../continuar.md).

O XeGfxAccel compilou para x86_64, UUID `CF7EE283-C231-307F-BF9A-CCE1FCF198CF`, sem mudança nas importações em relação à 04B. Uma cópia assinada localmente passou em `codesign --verify --strict`. Os 11 arquivos instalados conservaram seus hashes. A seleção não incluiu a suíte completa, GPU isolada ou boot do candidato.

## Notebook com o driver anterior

macOS 26.7.3 `25G342`, painel interno 1920 × 1080, brilho 979/1024, bateria, HDMI com presença na B e sem sinal externo ativo. Áudio interno e Bluetooth disponíveis. O inventário antes e depois permaneceu igual. A segunda série indica 60,01 Hz pelo relógio e total de pixels. Apenas a temperatura bruta da bateria estava disponível, 2931 na primeira leitura. Sem compilação nas janelas. Aplicativos e coleta continuaram em execução.

| Série e minuto | CPU total | WindowServer em um núcleo | Render ocupado | Boost em 40 consultas | Descarga instantânea |
|---|---:|---:|---:|---:|---:|
| A1 | 5,73% | 3,25% | 1,53% | 39 | 18,99 W |
| A2 | 7,30% | 4,58% | 2,40% | 37 | 17,92 W |
| A3 | 9,17% | 6,30% | 2,50% | 37 | 18,72 W |
| B1 | 5,44% | 8,18% | 3,03% | 33 | 13,61 W |
| B2 | 4,70% | 7,17% | 2,15% | 40 | 14,61 W |
| B3 | 4,47% | 6,80% | 1,71% | 40 | 13,24 W |

Cada série incluiu uma consulta final adicional com boost, totalizando 228 de 242. Na segunda série houve 27, 32 e 39 ativações e zero falhas de cópia no contador. O Acer usava 2.000 µs, 500 ms, 10 s e pool 256. O medidor aproveitou uma atualização nova por minuto. A descarga instantânea do notebook variou sob cargas diferentes, com o mesmo driver. Não há comparação A/B do candidato, leitura da tomada ou potência do pacote. **A economia e a meta de 3 W continuam sem confirmação.**

## Auditoria de energia

- `xg_i915_freq` indicou SLPC ativo, mínimo e frequência instantânea em 1.200 MHz nas oito extremidades. `xg_i915_busy` soma tempo por classe de motor. RC6 requer leituras próprias de residência. O sistema não expôs `debug.xegfx_rc6`.
- `intel_display_device.c` prevê FBC A e DMC no Display 13. A ativação de FBC não foi demonstrada. `xifbDmcFw` seleciona ADL-S/RPL-S e recusa o 46A3. `load -1` indica ausência de tentativa pelo IntelFB. Um programa prévio no registrador não prova atividade.
- `xefb_power=0`, `DC_STATE_EN=0`, PSR1 com habilitação desligada e contador zero. A propriedade inicial de PSR2 também tinha o bit de habilitação desligado. `err -1` não resolve a capacidade do painel. Sem residência demonstrada de PSR ou DC5/DC6.
- Referências consultadas em código local, sem transpor endereços privados. [WhateverXe](https://github.com/rodrigosalesf/WhateverXe-Enhanced/blob/d0065a4eeb30aa97c4c4746b271c9255458bb317/WhateverXe/kern_xe.cpp), [Linux i915](https://github.com/torvalds/linux/blob/7d0a66e4bb9081d75c82ec4957c50034cb0ea449/drivers/gpu/drm/i915/gt/intel_rc6.c), [drm-kmod](https://github.com/freebsd/drm-kmod/blob/c16de0f9fa84f70b9551f69fde837a7f3a73c0e9/drivers/gpu/drm/i915/gt/intel_rc6.c) e [XNU](https://github.com/apple-oss-distributions/xnu/blob/ac9718fb1af618d5ce8678d0dc6e8a58f252216f/osfmk/kern/thread_call.h). Cada referência conserva sua licença de origem.

## Evolução e retomada

Mantida a [escala da sessão 04B](relatorio-sessao-04b.md) de nove blocos com peso igual, **50% do escopo total** e **42,86% dos sete pilares**. Energia continua em 25% até a qualificação física. A próxima sessão é a 06, com duas filas, cancelamento e reuso de IOSurface. A 07 retoma a observabilidade de RC6. Instalação, suspensão real e HDMI físico ficam para validação autorizada.
