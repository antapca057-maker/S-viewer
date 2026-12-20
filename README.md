# S-viewer

Лёгкий просмотрщик изображений для Windows в стиле классического «Средства просмотра фотографий Windows», но с расширенной поддержкой форматов. Один `.exe`-файл, без установки и без дополнительных библиотек.

![Скриншот S-viewer]([[https://github.com...](https://private-user-images.githubusercontent.com/254140825/749931813-61307f3c-28c5-49e8-bd0e-b1617ebc337a.PNG?jwt=eyJ0eXAiOiJKV1QiLCJhbGciOiJIUzI1NiJ9.eyJpc3MiOiJnaXRodWIuY29tIiwiYXVkIjoicmF3LmdpdGh1YnVzZXJjb250ZW50LmNvbSIsImtleSI6ImtleTUiLCJleHAiOjE3OTc3Mzk1MDMsIm5iZiI6MTc5NzczOTIwMywicGF0aCI6Ii8yNTQxNDA4MjUvNzQ5OTMxODEzLTYxMzA3ZjNjLTI4YzUtNDllOC1iZDBlLWIxNjE3ZWJjMzM3YS5QTkc_WC1BbXotQWxnb3JpdGhtPUFXUzQtSE1BQy1TSEEyNTYmWC1BbXotQ3JlZGVudGlhbD1BS0lBVkNPRFlMU0E1M1BRSzRaQSUyRjIwMjYxMjIwJTJGdXMtZWFzdC0xJTJGczMlMkZhd3M0X3JlcXVlc3QmWC1BbXotRGF0ZT0yMDI2MTIyMFQwNDAwMDNaJlgtQW16LUV4cGlyZXM9MzAwJlgtQW16LVNpZ25hdHVyZT0zNGNiMmZiYzA2MTdmYjRiYzRlMWI4YjZiY2NhMGIwZjQ4NDNiNzJlMzZjNGY4YTVkNTkyZTljMmQ4MGM2Njk0JlgtQW16LVNpZ25lZEhlYWRlcnM9aG9zdCZyZXNwb25zZS1jb250ZW50LXR5cGU9aW1hZ2UlMkZwbmcifQ.1DS6OYrBDOPgb--FI2hDiT1V_DQAe0Bw_MUJk742bmQ)](https://github.com/user-attachments/assets/61307f3c-28c5-49e8-bd0e-b1617ebc337a)) <!-- Вставьте сюда ссылку на ваш скриншот из релиза -->

## Возможности

* **Определение формата по содержимому файла**, а не по расширению — откроются даже файлы с нестандартными именами (например, `image.webp.original` или `photo.jpg.clipped`).
* **Широкая поддержка форматов:** JPEG, PNG, BMP, GIF, TIFF, ICO, WebP (встроенный декодер), PSD, TGA, HDR, PIC, PNM. Через системные кодеки Windows также поддерживаются HEIC/AVIF, RAW и JXR.
* **Знакомый интерфейс:** меню «Файл, Правка, Открыть, Справка» и стеклянная нижняя панель с круглой центральной кнопкой.
* **Удобная навигация и зум:** масштабирование колесом мыши к точке под курсором, перетаскивание картинки мышью, листание файлов в папке стрелками.
* **Контекстное меню (ПКМ):** открыть с помощью, сделать фоном рабочего стола, открыть расположение файла, повернуть, копировать, удалить, свойства.
* **Интеграция с редакторами:** быстрый запуск в Paint, Paint.NET и IrfanView (если установлены), а также выбор и запоминание любой своей программы.

## Установка и запуск

1. Перейдите в раздел **[Releases](https://github.com)** и скачайте **`S-viewer.exe`**.
2. Запустите файл — установка не требуется.
3. Чтобы открывать картинки двойным щелчком: *правая кнопка на файле → Открыть с помощью → Выбрать другое приложение → `S-viewer.exe` → Всегда использовать*.

## Горячие клавиши

| Действие | Управление |
| :--- | :--- |
| **Масштаб** | Колесо мыши, `+` / `-`, кнопки внизу |
| **По размеру окна / 100%** | Центральная круглая кнопка, `Ctrl+0` / `Ctrl+1` |
| **Предыдущее / следующее** | `←` / `→`, кнопки внизу |
| **Повернуть влево / вправо** | `Ctrl+,` / `Ctrl+.`, кнопки внизу |
| **Открыть файл** | `Ctrl+O` или перетащить файл в окно |
| **Копировать в буфер** | `Ctrl+C` |
| **Удалить в корзину** | `Del` |

## Требования

* Windows 10 или Windows 11 (64-бит).

## Сборка из исходников

Проект собирается автоматически через GitHub Actions (MSYS2/MinGW).
* **Исходники:** `viewer.cpp`, `viewer.rc`, `app.ico`
* **Технологии:** Win32 API, WIC, GDI+, `libwebp`, `stb_image`

