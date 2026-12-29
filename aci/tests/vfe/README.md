# Testes de regressão da VFE em IOSurface

Execute como usuário comum no Acer. O teste usa o acelerador já iniciado a partir do estágio 7. Um processo novo carrega apenas o provedor escolhido. A camada de kernel e o Vulkan continuam os da instalação atual. Por padrão, um provedor avulso usa o tradutor instalado. O programa não abre janelas, não captura a tela e não altera a instalação. Use o diretório deste arquivo como pasta atual. O segundo argumento deve ser uma pasta nova.

```sh
/usr/bin/python3 -IB run.py /caminho/NVMTLDriverXe.bundle "$PWD/ensaio" --glass
/usr/bin/python3 -IB run.py audit "$PWD/ensaio"
```

Para testar em conjunto o plugin avulso e o tradutor compilados, acrescente `--translator /caminho/libnvmtl_translate.dylib`. O teste verifica assinatura, SHA-256, UUID e o caminho da imagem que resolveu o símbolo `nvmtl_translate` em cada processo. O mesmo argumento funciona em `tools/tests/gpu/archive.py`. Um bundle assinado deve permanecer intacto, por isso a substituição do tradutor exige um plugin avulso.

Também aceita o arquivo Mach-O assinado. Para um arquivo solto, usa os auxiliares AIR instalados ou os da pasta indicada por `--helpers /caminho/Contents/MacOS`. Um bundle completo mantém a própria assinatura e usa os auxiliares adjacentes. O parâmetro opcional `--disable XEGFX_ACI_VFE` fornece o valor 0 só aos clientes de teste. Só use com uma variável que existe na revisão examinada e confira o efeito nos resultados. A verificação offline confere a completude e a consistência dos JSONs, sem requisitar uma GPU ou reexecutar comandos nativos.

O código de saída 0 indica todos os casos corretos, 1 indica divergências observadas após conclusão dos comandos e 2 indica teste incompleto, incompatível ou inválido. O diretório de resultados contém a identidade do provedor, resumos por cenário, linhas brutas e imagens sintéticas de amostra. Para comparar imagens, confirme que os hashes de entrada do quadro coincidem. A referência da CPU é calculada de novo para cada entrada nativa. O primeiro quadro do CARenderer pode variar entre processos.

## Cobertura e origem

Os fontes são derivados do conjunto de testes VFE RC2, árvore 0c9f995. O carregador usa o `Lab.h` da UGE R2, adaptado para verificar caminho e UUID do método de inicialização e contar provedores. A suíte recusa execuções com dados faltantes e exige o dispositivo físico 46A3 informado por XeGfxProbe.

* `iosurface_alias.m` (638b2b1) confere duas escritas em BGRA e RGBA com dez combinações de uso da mesma superfície.
* `bindings.m` (c2350a0) testa 17 cenários, nos dois formatos, com três formas de despacho e duas passagens. Confere a área útil e bytes de proteção. `old` conta sentinelas intactas. `older_write` identifica a cor exata da primeira passagem reaparecendo após a troca de destino. `probe_bad` conta também leituras erradas do shader.
* `camadas.m` (becd1d8) compõe cinco cenas fora da tela com quatro quadros de 640×360 cada. Uma referência de CPU confere o filtro 3×3 aplicado à entrada real do CARenderer, admitindo um nível de diferença por canal. `prepass_pixels` identifica os pixels incorretos que ainda coincidem com a passagem intermediária escurecida.
* `glass.m` e `Glass.metal` (37a5cf2), incluídos por `--glass`, verificam transparência, gradientes, leitura sRGB, alpha pré-multiplicado e mistura por hardware em dez combinações. A cena sintética não mede diretamente o Liquid Glass do sistema.

## Controle no fork

No Acer 46A3 com macOS 25G342, a base `7007e77` apresentou divergências em 470.016 dos 1.271.808 pixels da matriz. O mesmo ocorreu ao desativar a correção com `--disable XEGFX_ACI_VFE`. As cenas `view`, `switch` e `replace` falharam nos dois controles. Com a correção, o resultado esperado é zero divergências na matriz e em todas as cenas, mantendo os testes de importação, gradientes e transparência corretos.
