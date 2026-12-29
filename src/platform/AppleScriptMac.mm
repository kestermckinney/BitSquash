#include "DesktopServices.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QProcess>

#import <AppKit/AppKit.h>

@interface BSArchiveCommand : NSScriptCommand
@end

@implementation BSArchiveCommand
- (id)performDefaultImplementation {
    id parameter = self.directParameter;
    if (![parameter isKindOfClass:NSString.class]) {
        self.scriptErrorNumber = -1700;
        self.scriptErrorString = @"An absolute archive or input path is required.";
        return nil;
    }
    const auto input = QString::fromNSString((NSString*)parameter);
    if (!QDir::isAbsolutePath(input) || !QFileInfo::exists(input)) {
        self.scriptErrorNumber = -43;
        self.scriptErrorString = @"The input must be an existing absolute path.";
        return nil;
    }
    const auto* name = self.commandDescription.commandName;
    const auto arguments = self.evaluatedArguments;
    QStringList args;
    if ([name isEqualToString:@"compress files"] || [name isEqualToString:@"extract archive"]) {
        id output = arguments[@"destination"];
        if (![output isKindOfClass:NSString.class] || !QDir::isAbsolutePath(QString::fromNSString((NSString*)output))) {
            self.scriptErrorNumber = -1700;
            self.scriptErrorString = @"An absolute destination path is required.";
            return nil;
        }
        const bool compressing = [name isEqualToString:@"compress files"];
        args << (compressing ? "compress" : "extract") << input << (compressing ? "--out" : "--to")
             << QString::fromNSString((NSString*)output);
        id preset = arguments[@"preset"];
        if ([preset isKindOfClass:NSString.class]) args << "--preset" << QString::fromNSString((NSString*)preset);
    } else if ([name isEqualToString:@"list archive"]) {
        args << "list" << input << "--json";
    } else if ([name isEqualToString:@"archive information"]) {
        args << "info" << input << "--json";
    } else if ([name isEqualToString:@"test archive"]) {
        args << "test" << input;
    } else if ([name isEqualToString:@"open archive"]) {
        args << "open" << input;
    } else {
        self.scriptErrorNumber = -1708;
        return nil;
    }
    const auto tool = QDir(QCoreApplication::applicationDirPath()).filePath("../Helpers/bitsquash");
    QProcess process;
    process.start(tool, args);
    if (!process.waitForStarted() || !process.waitForFinished(-1) || process.exitStatus() != QProcess::NormalExit) {
        self.scriptErrorNumber = -2700;
        self.scriptErrorString = @"BitSquash could not run the archive command.";
        return nil;
    }
    if (process.exitCode() != 0) {
        self.scriptErrorNumber = -2700;
        self.scriptErrorString = QString::fromUtf8(process.readAllStandardError()).trimmed().toNSString();
        return nil;
    }
    return QString::fromUtf8(process.readAllStandardOutput()).trimmed().toNSString();
}
@end

namespace bs {

void registerScripts() {
    [BSArchiveCommand class];
}

} // namespace bs
