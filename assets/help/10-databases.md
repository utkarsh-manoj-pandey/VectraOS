<!-- Programming | server | Databases | database databases sql sqlite sqlite3 db dbstudio table tables query statement select csv import export foreign key index diagram lessons learn -->
# Databases

[Vectra DB Studio](run:dbstudio) opens SQLite databases, the kind that most programs and phones use. A database is one file. It needs no server and no password.

To begin, choose **Example: a bookshop** on the start page, or **Just try something**. The twenty lessons under **Learn SQL** begin with the first `SELECT` and end with joins, sums and changes. Every lesson works on real tables and checks your answer.

## Tables

- A click on a table on the left shows its rows. Tables with millions of rows open at once, because only the part you see is read.
- Click on a cell and type. `Enter` finishes, `Tab` goes to the next field, `Escape` leaves the old value. `Delete` sets NULL, which means that there is no value.
- `Ctrl`+`E` shows the row as a form. In a column that points to another table, the magnifying glass lets you choose by name.
- **Row** adds a row, `Ctrl`+`D` duplicates one, `Ctrl`+`Delete` deletes the chosen rows.
- `Ctrl`+`C` and `Ctrl`+`V` work with Vectra Sheets and other spreadsheets.
- The field above the table looks for a word in all columns, or takes a condition such as `price > 10 and stock = 0`.
- A click on a heading sorts. A click with the right button on a value shows where it comes from and which rows of other tables point to it.
- `Ctrl`+`I` opens a panel for long texts, pictures and files.

**Nothing is written into the file until you choose Save changes** (`Ctrl`+`S`). Until then `Ctrl`+`Z` takes back one change after the other, also those made by statements.

## Statements

`Ctrl`+`T` opens an empty page. `F5` runs everything on it, `Ctrl`+`Enter` only the statement at the cursor. Names of tables and columns are completed with `Tab`. A mistake is marked at its place.

- Below the results you find the time each statement took. **Chart** draws them, **Export** writes csv, xlsx, json, SQL, Markdown or a web page.
- **Plan** explains how SQLite finds the rows, and whether an index would help.
- **Format** writes a statement neatly on several lines.
- A statement that takes too long can be stopped. The window stays usable.

## How tables belong together

**Diagram** draws all tables with lines between them. Move them with the mouse. The picture can be saved. **Structure** shows the columns of a table. There you add, rename and remove columns and make indexes, and **Change as SQL** rebuilds a table without losing its rows.

## From other programs

Drop a CSV file on the window. DB Studio recognises the separator, the headings and the kinds of values, and you can correct all of them before the table is made. The menu with the name of the file writes the whole database as SQL text, which other database programs can read.

## In the terminal

`sqlite3 FILE` works with the same files: `sqlite3 -box books.db "select * from books"`. The entry [sqlite3](run:guide%20sqlite3) of the system guide explains more.

Databases of servers such as MySQL or PostgreSQL cannot be opened. Their exports as CSV can.
