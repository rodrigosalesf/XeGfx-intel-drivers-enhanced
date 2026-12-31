# Cadência e qualidade no eDP de 60 Hz · 46A3

**Resultado de campo em 31/12/2026.** O painel manteve aproximadamente 60 Hz, mas uma janela sob composição pesada ficou perto de 46 FPS em duas séries independentes. Uma condição com vidro nativo e redimensionamento chegou a 39,68 FPS. A meta de 60 FPS contínuos segue aberta.

O sistema testado era um Acer A515-57, Intel 8086:46A3, Display 13, 1920 × 1080 e macOS 26.7.3 (25G342). A pilha ativa era ACI-R1 no kernel e 09C em espaço de usuário. A linha de base do código da fork é [1dbe8de](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/commit/1dbe8de4931f6c837ffdf546b5be927ec121d615). O par experimental compilado nesta frente não foi iniciado no notebook. As medições abaixo quantificam o problema na versão instalada.

## O que medimos

Cada processo mede 240 entregas após 30 quadros de aquecimento. A taxa média soma os intervalos e divide pela duração total dentro das rodadas. Um intervalo longo excede 1,5 período nominal. A marca de 16,67 ms também é coletada separadamente. A taxa do painel é estimada pela diferença entre duas leituras de `PIPE_FRMCOUNT_A`. O cliente usa os horários positivos de [MTLDrawable.presentedTime](https://developer.apple.com/documentation/metal/mtldrawable/presentedtime). Outras janelas também podem alterar os contadores do driver.

| Grupo | Rodadas | FPS | Intervalos longos |
|---|---:|---:|---:|
| Simples | 2 | 59,75 | 2/478 |
| 28 camadas animadas, transparências e sombras | 8 | 46,08 | 570/1.912 |
| Repetição simples | 2 | 59,50 | 4/478 |
| Repetição com as mesmas camadas | 8 | 46,12 | 571/1.912 |
| Camadas com pulso recente, série de janelas | 2 | 46,50 | 137/478 |
| Mesmo cenário com NSGlassEffectView | 2 | 38,92 | 251/478 |
| Mesmo cenário com variação de largura entre 544 e 640 pontos | 2 | 39,24 | 248/478 |
| Vidro nativo e variação de largura | 2 | 39,68 | 236/478 |

As duas matrizes inverteram a ordem dos cinco casos na segunda passagem. A segunda mediu 59,86 a 60,14 Hz no pipe. Na primeira, a composição com dois drawables apresentou 46,37 FPS e com três, 45,78 FPS. A dispersão impede concluir que um limite seja superior. A série de janelas manteve três drawables, repetiu os quatro casos em ordem inversa e usou o mesmo cliente em todas as rodadas. Houve 6.720 carimbos válidos nas 28 rodadas principais. Os dados não medem diretamente o Mission Control nem provam a causa interna de uma queda no WindowServer.

Duas janelas adicionais com amostragem do último registro global do ACI-R1 cobriram 479 confirmações. Dos 477 intervalos consecutivos, 135 ultrapassaram 1,5 período. Em 32 o período já tinha transcorrido antes do despacho do novo trabalho, mesmo contando a incerteza de amostragem. Essas fases vêm do trabalhador do driver instalado. Uma correção do instante de confirmação do plano só cobre parte do caminho.

## O que a fila do cliente mudou

O plano `buffers` do [coletor](../tools/panel60/record.py) fez mais 12 rodadas no mesmo Acer, com o mesmo executável dos ensaios de vidro, em seis pares adjacentes. A segunda passagem inverteu toda a ordem. O limite de dois ou três drawables é local à janela. Todas as rodadas usaram sincronização vertical e o pulso disponível mais recente. O intervalo do pedido até a apresentação parte do instante anterior a `nextDrawable` e termina em `presentedTime`. Inclui a espera pelo recurso e não mede latência do mouse.

| Condição | FPS com 2 / 3 | Mediana do pedido à tela com 2 / 3 | Intervalos longos com 2 / 3 |
|---|---:|---:|---:|
| Vidro | 40,80 / 42,12 | 77,43 / 97,38 ms | 225 / 202 de 478 |
| Redimensionamento | 39,84 / 39,95 | 79,46 / 97,74 ms | 236 / 234 de 478 |
| Ambos | 37,89 / 39,46 | 80,57 / 98,06 ms | 267 / 243 de 478 |
| Conjunto | 39,47 / 40,48 | 79,84 / 97,79 ms | 728 / 679 de 1.434 |

A mediana foi menor com dois drawables nos seis pares. A diferença das medianas agrupadas foi de 17,95 ms. Cada configuração venceu três pares em FPS. O menor tempo até a apresentação veio com mais intervalos longos no conjunto. Isso não justifica forçar uma fila de profundidade fixa para o desktop. O contador físico ficou entre 59,94 e 60,11 Hz.

Em 1.781 das 2.880 solicitações medidas no plano `buffers`, a espera por `nextDrawable` passou de um período. Após obter a superfície, o p95 do tempo até o retorno de `commit` foi de 1,49 ms com duas e 1,51 ms com três. Essa medição do lado do cliente não isola a execução na GPU nem atribui a retenção a um componente individual. Relacionar as confirmações do plano às fases do trabalhador é a próxima comparação no par experimental.

Somadas as quatro séries, 9.600 solicitações tiveram confirmação após o aquecimento. Dos 9.560 intervalos, 3.426 ultrapassaram 1,5 período. O maior durou 66,65 ms com vidro e redimensionamento. As contagens servem para auditar o conjunto de cargas, que difere do uso médio do desktop. A análise subtrai os horários registrados em nanossegundos inteiros antes de comparar com 16,67 ms. Um intervalo exatamente no limite fica separado dos excessos.

## Entrega de engenharia

- [XeGfxIntelFB](../kexts/XeGfxIntelFB/intelfb.cpp) usa um framebuffer derivado de IONDRVFramebuffer. O perfil qualificado de 6 bpc volta a conferir o estado em `modeSet`, `setDisplayMode`, `powerBody` e na retomada do WindowServer. Até três trocas aceitas cobrem um stream atrasado. A mudança usa a mesma escrita de `PLANE_SURF` e respeita os campos do firmware. `-xegfx_nodither` serve de controle negativo com `-xegfx-adlp-visual` ou `xegfxaci=1`. Uma desativação numérica explícita tem precedência.
- [Espera pelo plano](../kexts/XeGfxIntelFB/xifb_pacing.h) e [acelerador](../kexts/XeGfxAccel/accel/nvrm-accel.cpp) usam `-xegfx_vsync_tune` no par compatível. O trabalhador compartilha a interrupção de VBlank. Acordar permite conferir o estado. Exigem-se o armamento correto e `PLANE_SURFLIVE`. Repetir a mesma base exige avanço do contador. Uma interrupção perdida tem prazo limitado e o retorno ao firmware preserva os mapeamentos em falha.
- `-xegfx_lazy_map` adia a visão virtual de CPU de uma IOSurface BGRA de 7.680 bytes por linha até precisar de cópia. As páginas do plano continuam mapeadas para exibição. A rota de contingência valida a origem antes de devolver o plano ao firmware.
- `-xegfx_present_trace` separa o intervalo entre confirmações nas fases de entrega, preparação e espera. [Contadores](../kexts/XeGfxAccel/accel/xe_panel_timing.h) e [testes com o trabalhador real em simulação](../tools/tests/host/fbsim/panel_worker.h) verificam recusa, retenção, cópia de emergência e uma única conclusão. As opções são independentes e desligadas por padrão.

## Critérios que seguem em aberto

O painel qualificado já apresentou `PIPE_MISC_A=0x01800150`, 6 bpc, dithering espacial. PSR1, PSR2 e FBC estavam com o bit de habilitação limpo nas coletas. A política de energia foi preservada. O plano estava linear. A GGTT atual contém os dados da imagem. Tile-Y em Display 13 exige uma DPT e o modificador confirmado pelo produtor. O código recusa esse caminho enquanto os dois requisitos não forem atendidos.

Na revisão [f0e9909](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/commit/f0e990914c345e862f0bd16cbf3ac35f4f290ebf), 22 verificações selecionadas passaram, incluindo compilação x86_64, 181 cenários positivos e detecção de 30 falhas deliberadas. O modelo completou 600 trocas diretas em 600 atualizações sem mapa adicional da CPU, com chegada entre 1 e 14 ms. A extensão do laboratório de janelas em [2791eee](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/commit/2791eee6b089af6a3849ae3047a2e3fca8a8f46a) preserva o código das extensões. Os testes não qualificam o novo boot, o retorno de suspensão física, o consumo de energia ou a aparência óptica dos gradientes.

[Guia do cliente e das leituras](../tools/panel60/README.md) · [Contratos e comandos](../tools/tests/README.md#internal-panel-recovery). Comparar primeiro o mesmo par com telemetria, depois cada opção isolada. Rejeitar qualquer aumento de cópias, timeouts, quadros sem confirmação ou defeitos visuais. Não comparar revisões diferentes como se apenas uma opção tivesse mudado.

## Referências de projeto

- O i915 do Linux v6.12 descreve os campos do pipe, a seleção de dithering e as condições de DPT. Referência de comportamento pelos arquivos do driver com seus avisos de licença Intel/MIT. [Registradores](https://github.com/torvalds/linux/blob/v6.12/drivers/gpu/drm/i915/i915_reg.h#L1708-L1737) · [Configuração](https://github.com/torvalds/linux/blob/v6.12/drivers/gpu/drm/i915/display/intel_display.c#L3249-L3296) · [VBlank](https://github.com/torvalds/linux/blob/v6.12/drivers/gpu/drm/i915/display/intel_vblank.c#L120-L130) · [DPT](https://github.com/torvalds/linux/blob/v6.12/drivers/gpu/drm/i915/display/intel_fb.c#L812-L820) · [Display 13](https://github.com/torvalds/linux/blob/v6.12/drivers/gpu/drm/i915/display/intel_display_device.h#L131).
- A espera usa KPIs publicados pelo XNU, revisão ac9718f, APSL 2.0. [Símbolos](https://github.com/apple-oss-distributions/xnu/blob/ac9718fb1af618d5ce8678d0dc6e8a58f252216f/config/Mach.exports) · [Despertar](https://github.com/apple-oss-distributions/xnu/blob/ac9718fb1af618d5ce8678d0dc6e8a58f252216f/iokit/Kernel/IOLocks.cpp#L106-L109).
- O agendamento dinâmico é uma decisão do compositor. Referência do Mutter 48.0, LGPL 2 ou posterior. [Relógio de quadro](https://github.com/GNOME/mutter/blob/48.0/clutter/clutter/clutter-frame-clock.c#L1030-L1045).
- O cliente usa a camada de apresentação do macOS e o efeito nativo do AppKit. [Tamanho da fila local](https://developer.apple.com/documentation/quartzcore/cametallayer/maximumdrawablecount) · [Vidro nativo](https://developer.apple.com/documentation/appkit/nsglasseffectview).
