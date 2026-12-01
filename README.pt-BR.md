[English](README.md) | **Português**

# Clip Fitter

Um pequeno aplicativo para Windows que cria cópias de clipes de vídeo cortadas no quadro exato e
que cabem dentro de um limite de tamanho (20 MB por padrão), mantendo a resolução e a taxa de
quadros originais. Feito para compartilhar clipes de jogos onde o envio tem tamanho limitado. O
vídeo é codificado em H.264 na GPU com o NVIDIA NVENC, ou na CPU com o x264 em PCs sem ele.

![Clip Fitter com um clipe de Rocket League aberto](docs/main-window.png)

## Recursos

- **Corte de clips:** Corte seus clips no frame exato que desejar.
- **Cabe no limite de tamanho.** A taxa de bits é calculada a partir do limite e da duração da
  seleção; se ainda assim a cópia ficar grande demais, ela é codificada de novo até caber.
- **Controle de áudio.** Mantenha ou descarte cada faixa, ajuste o volume dela e um volume geral
  (até 300%) e misture as faixas mantidas em uma só (ativado por padrão).
- **Prévia do resultado real.** O player renderiza a cópia de verdade, então você vê a compressão e
  ouve as mudanças no áudio antes de salvar.
- **Menu do botão direito.** Abra um vídeo no Clip Fitter ou comprima-o na hora, sem abrir a janela.
- **Atualização automática.** Ao abrir, o aplicativo procura uma versão mais nova no GitHub e
  pergunta antes de instalá-la. Desmarque **Auto-update** para desativar.

![O player de prévia tocando a cópia renderizada](docs/preview-player.png)

## A reescrita em C++

O Clip Fitter foi reescrito de C# e .NET para C++ nativo. A interface é desenhada com Direct2D e
DirectComposition, e o vídeo é decodificado na GPU pelas bibliotecas do FFmpeg. O runtime do .NET
e o `ffprobe` não são mais necessários.

| | Versão em C# | Agora |
|---|---|---|
| Janela na tela após abrir o programa | 520 ms | 70 ms |
| Abrir um vídeo até aparecerem as imagens de START e END | 1,0–1,3 s | 0,16–0,25 s |
| Pular para um quadro distante logo após abrir | 220 ms | 30 ms |
| Player de prévia: avançar ou voltar um quadro | 130–170 ms | 5 ms |
| Player de prévia: ir para outro ponto | 200 ms | 115 ms |
| Play preview até começar a tocar (seleção de 10 s) | 4,0 s | 3,5 s |

Medido em um PC com GPU NVIDIA, com um clipe de teste de 60 segundos em 1080p60 (50 Mbit/s, um
keyframe a cada meio segundo); tempos típicos (mediana), e para a janela, aberturas repetidas. O
passo com as setas é instantâneo e a reprodução mantém 60 fps nas duas versões. Um caso ficou mais
lento: a versão em C# continuava decodificando o clipe inteiro para o disco e, depois disso, seus
saltos distantes levavam menos de 10 ms, contra cerca de 30 ms agora.

## Requisitos

- Windows 10 ou 11, 64 bits
- Recomendado: uma GPU NVIDIA com driver atualizado. Sem ela, o vídeo é codificado na CPU, o que é
  mais lento (a seção OUTPUT mostra qual está em uso)
- [ffmpeg](https://ffmpeg.org/download.html): `ffmpeg.exe` ao lado do aplicativo, no `PATH` ou em
  `C:\ffmpeg\bin`

A interface do aplicativo é em inglês.

## Compilação

É preciso ter o [Visual Studio 2022](https://visualstudio.microsoft.com/) com a carga de trabalho
de desenvolvimento para desktop com C++, o [CMake](https://cmake.org/download/) e o
[Ninja](https://ninja-build.org/) no `PATH`, e as bibliotecas do FFmpeg: baixe
[ffmpeg-n8.1-latest-win64-lgpl-shared-8.1.zip](https://github.com/FFmpeg-Builds/FFmpeg-Builds/releases/download/latest/ffmpeg-n8.1-latest-win64-lgpl-shared-8.1.zip)
e extraia em `third_party\ffmpeg\`. Depois, na pasta do repositório:

```powershell
.\build.bat
```

O script gera `app\ClipFitter.exe` com as DLLs do FFmpeg ao lado.

### Uma cópia para compartilhar

Isto compacta o aplicativo compilado junto com o `ffmpeg.exe` (obtido de `C:\ffmpeg`), de modo que
o outro PC só precisa do Windows:

```powershell
.\build-portable.ps1
```

O script gera `dist\ClipFitter.zip`: descompacte em qualquer lugar e execute
`ClipFitter\ClipFitter.exe`. Se o ffmpeg estiver em outro lugar, acrescente `-FfmpegFolder <pasta>`.
Se o Windows disser que a execução de scripts está desabilitada, use
`powershell -ExecutionPolicy Bypass -File .\build-portable.ps1`.

Compilações do ffmpeg feitas com `--enable-gpl` são software GPL: se você compartilhar o zip,
informe também onde está o código-fonte do ffmpeg. As licenças vão dentro do zip.

## Como usar

1. Abra um vídeo, ou arraste um para a janela ou para o exe.
2. Defina o primeiro e o último quadro a manter.
3. Escolha as faixas de áudio e o limite de tamanho.
4. Clique em **Play preview** para conferir o resultado e depois em **Create copy**.

A cópia é salva ao lado do original como `nome (20MB).mp4`, a menos que você escolha outro nome.
Os tamanhos usam 1 MB = 1.000.000 bytes.

### Controles

| Onde | Entrada | Ação |
|---|---|---|
| Janela principal | Seta esquerda / direita | Move o quadro selecionado (START ou END) em um |
| Player de prévia | Espaço | Reproduzir / pausar |
| Player de prévia | Seta esquerda / direita | Voltar / avançar 10 segundos |
| Player de prévia | `,` / `.` | Voltar / avançar um quadro |
| Player de prévia | Roda do mouse | Aumentar / diminuir o volume em 5% |
| Player de prévia | F ou clique duplo | Tela cheia |
| Player de prévia | Esc | Sair da tela cheia ou fechar o player |

### Menu do botão direito

Clique em **Add to right-click menu** na parte de baixo da janela para adicionar duas entradas para
arquivos `.mp4`, `.mkv` e `.mov`, apenas para o seu usuário:

- **Open with Clip Fitter**: abre o vídeo no aplicativo.
- **Compress with Clip Fitter**: grava uma cópia do vídeo inteiro ao lado do original usando o seu
  último limite de tamanho, com todas as faixas de áudio misturadas em uma. Nenhuma janela aparece,
  a não ser que algo falhe.

As entradas apontam para o local onde o exe estava quando você as adicionou; se movê-lo,
adicione-as de novo. Para removê-las, execute `.\context-menu.ps1 -Remove`.

## Desenvolvimento

[src/README.md](src/README.md) (em inglês) descreve como o aplicativo funciona, onde fica cada
coisa e o autoteste. `clip_fitter.pyw` é a versão original em Python, mantida como referência.
