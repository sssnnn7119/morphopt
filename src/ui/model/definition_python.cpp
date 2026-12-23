#include "definition.h"
#include "application/kernel.h"

#include <QCache>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>

namespace morphopt::ui::definition
{
    namespace
    {
        bool isCommentLiteral(const QString &source, qsizetype position)
        {
            const auto lineStart = position == 0 ? 0 : source.lastIndexOf('\n', position - 1) + 1;
            return source.mid(lineStart, position - lineStart).trimmed().startsWith('#');
        }

        // Without an interpreter, locate the function and its outer statements.
        // Keep line numbers intact while ignoring comments and string contents.
        Callback locateCallback(QString source, const QString &function, int cursor)
        {
            static const QRegularExpression literals(
                R"PY(#[^\n]*|("""|''')(?:\\.|(?!\1).)*\1|("(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*'))PY",
                QRegularExpression::DotMatchesEverythingOption);
            Callback result;
            auto matches = literals.globalMatch(source);
            while (matches.hasNext())
            {
                const auto match = matches.next();
                const auto start = match.capturedStart();
                // Without Python, only rewrite simple, unprefixed strings with unambiguous spelling.
                const auto token = match.captured(2);
                if (!token.isEmpty() && !isCommentLiteral(source, start) &&
                    (!start || !source.at(start - 1).isLetterOrNumber()))
                {
                    // A previous rename may have added JSON-escaped quotes to the name.
                    const auto value =
                        token.contains('\\')
                            ? QJsonDocument::fromJson(("[" + token + "]").toUtf8()).array().at(0).toString()
                            : token.mid(1, token.size() - 2);
                    if (!value.isEmpty())
                    {
                        result.literals.append({value, start, match.capturedEnd()});
                    }
                }
                for (qsizetype i = start; i < match.capturedEnd(); ++i)
                {
                    if (source[i] != '\n')
                    {
                        source[i] = i == start && match.captured(0)[0] != '#' ? QChar('"') : QChar(' ');
                    }
                }
            }
            const auto def = QRegularExpression(R"(^def[ \t]+)" + QRegularExpression::escape(function) +
                                                    R"(\s*\(\s*([a-zA-Z_]\w*)?[^)]*\)[ \t]*(?:->[^\n:]+)?:[ \t]*)",
                                                QRegularExpression::MultilineOption)
                                 .match(source);
            if (!def.hasMatch())
            {
                return {function + " ?"};
            }
            if (!cursor || def.captured(1).isEmpty() || source.mid(def.capturedEnd(), 1) != "\n")
            {
                return result;
            }

            const auto lines = source.split('\n');
            int depth = 0;
            bool continued = false;
            for (int i = source.left(def.capturedEnd()).count('\n') + 1; i < lines.size(); ++i)
            {
                const auto &line = lines[i];
                const auto statement = line.trimmed();
                if (statement.isEmpty())
                {
                    continue;
                }
                if (!depth && !continued)
                {
                    if (!line[0].isSpace())
                    {
                        break;
                    }
                    const auto indent = line.left(line.indexOf(statement));
                    if (result.indentation.isEmpty())
                    {
                        result.indentation = indent;
                    }
                    if (indent == result.indentation && !statement.startsWith('"') && !statement.startsWith("elif ") &&
                        !statement.startsWith("else:") && !statement.startsWith("except") &&
                        !statement.startsWith("finally:"))
                    {
                        if (result.line && i + 1 > cursor)
                        {
                            break;
                        }
                        result.line = i + 1;
                        result.argument = def.captured(1);
                    }
                }
                for (const auto c : statement)
                {
                    depth += QStringLiteral("([{").contains(c) - QStringLiteral(")]}").contains(c);
                }
                continued = statement.endsWith('\\') || statement.startsWith('@');
            }
            return result;
        }
    }

    Callback inspectCallback(const QString &source, const QString &function, int cursor)
    {
        static QCache<QString, Callback> parsed(16);
        auto command = qEnvironmentVariable("MORPHOPT_PYTHON");
        if (command.isEmpty() && kernelAvailable())
        {
#ifdef Q_OS_WIN
            command = "python.exe";
#else
            command = "python3";
#endif
        }
        const auto key = command + "\n" + function + "\n" + QString::number(cursor) + "\n" + source;
        if (const auto *cached = parsed.object(key))
        {
            return *cached;
        }

        // The optional interpreter performs full syntax checks without running the objective.
        if (command.isEmpty() || QStandardPaths::findExecutable(command).isEmpty())
        {
            return locateCallback(source, function, cursor);
        }
        static const auto parse = QString::fromLatin1(R"PY(
import ast, io, json, sys, tokenize
body, function, row = json.loads(sys.stdin.buffer.read())

def strings():
    # Token positions count code points. QString indexes UTF-16 code units.
    lines = body.split("\n")
    starts = [0]
    for text in lines:
        starts.append(starts[-1] + len(text.encode("utf-16-le")) // 2 + 1)
    def offset(pos):
        line, col = pos
        return starts[line - 1] + len(lines[line - 1][:col].encode("utf-16-le")) // 2
    for token in tokenize.generate_tokens(io.StringIO(body).readline):
        if token.type == tokenize.STRING:
            try:
                value = ast.literal_eval(token.string)
            except (ValueError, SyntaxError):
                continue
            if isinstance(value, str):
                yield value, offset(token.start), offset(token.end)

try:
    fn = next(node for node in ast.parse(body).body if isinstance(node, ast.FunctionDef) and node.name == function)
    args = fn.args.posonlyargs + fn.args.args
    statements = fn.body[1:] if len(fn.body) > 1 and ast.get_docstring(fn) is not None else fn.body
    statement = next((item for item in statements if item.end_lineno >= row), statements[-1])
    decorators = getattr(statement, "decorator_list", ())
    line = decorators[0].lineno if decorators else statement.lineno
    prefix = body.splitlines()[line - 1][:statement.col_offset]
    print(json.dumps(["", args[0].arg if args else "", prefix, line if args and prefix.isspace() else 0, list(strings())]))
except StopIteration:
    print(json.dumps([function + " ?"]))
except (SyntaxError, ValueError, tokenize.TokenError) as error:
    print(json.dumps([str(error)]))
)PY");
        QProcess process;
        process.start(command, {"-I", "-S", "-c", parse});
        if (!process.waitForStarted(1500))
        {
            return locateCallback(source, function, cursor);
        }
        process.write(QJsonDocument(QJsonArray{source, function, cursor}).toJson(QJsonDocument::Compact));
        process.closeWriteChannel();
        if (!process.waitForFinished(5000) || process.exitCode() != 0)
        {
            process.kill();
            process.waitForFinished(500);
            return locateCallback(source, function, cursor);
        }
        const auto data = QJsonDocument::fromJson(process.readAllStandardOutput()).array();
        if (data.size() != 5 && data.size() != 1)
        {
            return locateCallback(source, function, cursor);
        }
        Callback result{data.first().toString()};
        if (data.size() == 5)
        {
            result = {QString(), data[1].toString(), data[2].toString(), data[3].toInt()};
            for (const QJsonValue token : data[4].toArray())
            {
                result.literals.append({token[0].toString(), token[1].toInt(), token[2].toInt()});
            }
        }
        parsed.insert(key, new Callback(result));
        return result;
    }
}
