# XeGfx 09C · Metal, AIR e vídeo no Intel 8086:46A3

Em 31/12/2026 o Acer A515-57 com macOS 26.7.3 (25G342) recebeu o plugin Metal, o tradutor AIR e a biblioteca de vídeo da revisão [612b23a](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/commit/612b23aaffc6da5ba552b97c6a30aa058e9f4891). Os componentes de kernel e as opções globais permaneceram iguais. Três processos novos identificaram os três binários em memória pela API padrão do Metal. A máquina permaneceu no mesmo boot. A ativação pelo WindowServer continua pendente.

## Tempo por quadro com o Metal do sistema

O cliente derivado de [cadence.m](../tools/tests/gpu/cadence.m) abriu `MTLCreateSystemDefaultDevice()` sem injetar bibliotecas e conferiu os UUIDs carregados. A cena move uma faixa sobre um gradiente de 512 × 512 com o relógio do painel. Cada versão passou por três processos, cada um com 12 quadros de aquecimento, 96 medidos e 16 solicitações de bibliotecas ao longo da animação. O teste verificou também a saída das 16 funções compiladas, totalizando 88.080.384 pixels por versão.

| Medição | 06C | 09C |
|---|---:|---:|
| Mediana do quadro | 0,794 ms | 0,782 ms |
| p95 do quadro | 9,780 ms | 1,376 ms |
| p95 considerando só os processos 2 e 3 | 1,775 ms | 1,389 ms |
| p95 de quadro com pedido de biblioteca | 28,185 ms | 8,919 ms |
| p95 de quadro sem pedido | 1,297 ms | 1,187 ms |
| p99 de quadro sem pedido | 9,734 ms | 12,985 ms |
| p95 do tempo bloqueado ao pedir biblioteca | 27,162 ms | 0,405 ms |
| p95 até a biblioteca estar pronta | 27,186 ms | 1,840 ms |
| Quadros acima de 16,664485 ms | 10 de 288 | 3 de 288 |

A 06C rodou primeiro. Os caches foram mantidos. O p95 por processo foi 26,835, 2,275 e 1,391 ms na 06C e 1,253, 1,376 e 1,551 ms na 09C. O primeiro processo da 06C explica boa parte da diferença. Excluir o primeiro processo de cada versão reduz a vantagem observada e o p99 sem pedido piorou. O teste mede a conclusão do trabalho fora da tela. Não mede a apresentação de janelas nem permite atribuir a diferença inteira ao driver.

## Comparação intercalada de compilação

Para reduzir o efeito da ordem, o teste de laboratório `gpu_cadence` alternou um controle síncrono `3922414` com `612b23a` usando o mesmo tradutor em ambos. São dois grupos ABBAABBA e BAABBAAB. Este controle é diferente da instalação 06C. A tabela inclui todos os processos e mantém as execuções lentas.

| Medida | Controle | 09C |
|---|---:|---:|
| p95 do quadro, primeira ordem | 3,068 ms | 7,026 ms |
| p95 do quadro, ordem inversa | 3,276 ms | 1,660 ms |
| p95 do quadro, 768 por versão | 3,276 ms | 6,314 ms |
| p95 do chamador, 128 pedidos | 7,066 ms | 0,607 ms |
| p95 até a biblioteca ficar pronta | 7,073 ms | 5,475 ms |
| p95 dos quadros sem pedido | 1,575 ms | 6,515 ms |
| Prazos excedidos | 6 de 768 | 6 de 768 |

Seis dos oito pares melhoraram no p95, mas o p95 agregado piorou. Em 640 quadros sem pedido por lado, 11 do controle e 40 da 09C passaram de 5 ms. Um único processo da 09C concentrou 25 desses 40. O p95 entre o sinal do relógio e o início do trabalho ficou em 0,038 ms nos dois lados. A cauda cresceu no intervalo que inclui gravação, envio e espera pela conclusão. Separar essas etapas é a prioridade após o boot. A redução de bloqueio ao pedir compilação é mais consistente que a mudança do tempo total.

## Cor BGRA e duas filas

O ANV Vulkan 1.4.363 do Acer oferece leitura de armazenamento sem formato explícito para RGBA8, porém não para BGRA8. No caminho experimental `NVMTL_TILE_SHADING`, o plugin cria uma vista RGBA da memória privada elegível e seleciona a variante AIR que troca o vermelho e o azul ao ler e escrever. A máscara individual de cada anexo integra a chave de cache. A ausência da variante permite a conversão temporária na GPU quando compatível.

O teste [gpu_tile](../tools/tests/gpu/tile.m) cobre quatro combinações de dois anexos, RGBA exclusivo de renderização, liberação do recurso pelo aplicativo e duas filas ordenadas por evento. O consumidor pode devolver o controle antes do sinal pendente de uma segunda fila em comandos privados. As esperas de apresentação e superfícies foram preservadas. O caminho recusa vistas externas, subníveis e combinações incompatíveis de formato, amostragem ou IOSurface. A opção continua desligada por padrão.

O [teste de 720p](../tools/tests/gpu/tileflow.m) usou oito aquecimentos e 96 quadros por processo. A versão A é a primeira correção funcional `69d99d9`, com duas transferências e uma textura temporária. A versão B é `612b23a`. Toda leitura de volta e conferência dos quatro canais ficou fora do tempo. Cada lado de cada série conferiu 353.894.400 pixels em 384 quadros. O tradutor foi o mesmo nos dois lados de cada série.

| Série | p95 de A | p95 de B | Acima de 16,67 ms em A | Acima de 16,67 ms em B |
|---|---:|---:|---:|---:|
| ABBAABBA, B instalado | 28,530 ms | 1,590 ms | 237 | 0 |
| BAABBAAB, ambos isolados | 31,736 ms | 1,519 ms | 175 | 1 |

Nos oito pares, a versão B reduziu o p95. A mediana do acréscimo de `currentAllocatedSize` durante a gravação caiu de 3.932.160 para zero bytes. A contagem cobre o temporário da cena. O resultado vale para o caminho experimental e não estima o uso de RAM do sistema.

## Mesh e limites de segurança

O primeiro cliente validou dois desenhos de mesh direto e perdeu o dispositivo Vulkan (`VK_ERROR_DEVICE_LOST`) ao usar o estágio object, após 11,138 s. O sistema continuou no mesmo boot e quatro controles em processos novos passaram. A instrução exata responsável permanece desconhecida. O protótipo de computação com limite fixo de grupos evitou a perda nessa execução e atualizou o contador do shader, mas leu a cor de fundo em vez do triângulo. O teste positivo `gpu_mesh` continua pendente de correção.

O release recusa a criação de pipelines com object no Intel antes de enviar trabalho. O teste `gpu_meshguard` confirma a recusa síncrona e assíncrona e os 2.048 pixels do desenho direto. A compilação assíncrona de mesh passa a usar uma cópia do descritor e a fila limitada de compilação. O ANV consultado não anuncia mesh/task nativos nem geração de comandos pelo dispositivo.

## Testes, vídeo e painel

- A CI local na revisão `09a74d8` passou nos 33 trabalhos selecionados. O núcleo Rust do tradutor da revisão `3d6b162` passou em 2.530 casos. A interface passou em 57 e ignorou quatro dependentes de arquivos externos ausentes. Os fontes do tradutor permaneceram iguais na revisão instalada.
- Na versão `612b23a`, passaram o build de release, os testes do analisador de tempos, o contrato de limites de malha com ASan e UBSan e 15 trabalhos selecionados na GPU. Após instalar, os nove trabalhos `gpu_surface`, `gpu_events`, `gpu_air`, `gpu_async`, `gpu_meshguard`, `gpu_tile`, `gpu_video_metal`, `gpu_display` e `gpu_webkit` passaram com conferência estrita. Há sobreposição entre as seleções.
- O caminho de vídeo para Metal conferiu 94.469.760 componentes em 22 quadros AVC, HEVC e PQ de 10 bits e detectou duas alterações deliberadas. O controle IOSurface alternou duas filas em 24 conclusões, com 737.280 pixels e 196.608 bytes de preenchimento intactos.
- O painel interno de 1920 × 1080 mediu 240 intervalos a 60,008 Hz sem intervalos longos. Uma cena local do WebKit completou 64 quadros, com mediana de 16 ms, p95 de 24 ms e máximo de 36 ms. O p95 ainda excede o prazo de um quadro a 60 Hz. Esses dados não qualificam HDR físico, HDMI, energia ou sono.

### Identidade das imagens

| Componente | UUID da imagem de código na 09C |
|---|---|
| Metal | `448B3BC7-2C65-38B0-B6B5-B0B0FF7DEBDE` |
| Tradutor AIR | `3F4A0C99-B5ED-326E-AE5B-7180A64C6F97` |
| Vídeo | `52871F48-7A0E-370F-91A5-09E4EF8AA65B` |

O plugin de referência de BGRA foi `69d99d9` (SHA-256 iniciado por `0cd147c04315`). As imagens de laboratório de Metal e AIR usaram `cdb4fa352bf5` e `4a9e9b79a6b4`. A biblioteca de vídeo testada foi `8161741eb83d`. Os UUIDs de código foram conferidos novamente depois da assinatura local. Não há binários ou material de assinatura nesta publicação.

## Referências

- [ANV, propriedades de formato no Mesa bffd9194](https://gitlab.freedesktop.org/mesa/mesa/-/blob/bffd91947efc1932da99aca69fc540d6d4201b0c/src/intel/vulkan/anv_formats.c), MIT. Decisão baseada também nas propriedades da GPU ativa.
- [Especificação de Metal](https://developer.apple.com/metal/Metal-Shading-Language-Specification.pdf) e [Vulkan, vistas de imagem](https://docs.vulkan.org/spec/latest/chapters/resources.html#resources-image-views).
- [Exemplos de sintaxe de metal2vulkan ca078701](https://github.com/steelbrain/metal2vulkan/tree/ca0787012b3afa603bcf5f75b08907e6dd84abf9/crates/metal2vulkan-validation/fixtures/public), LGPL-3.0-or-later ou GPL-2.0-or-later. Os novos casos usam shaders e valores esperados próprios.
